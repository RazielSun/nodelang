// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Runs the native tools. Every diagnostic and every format comes from their output; there is no checking code in the
// extension. Dialect extensions run their own tools through the same code (the exported API's runTool / registerChecker).
import { execFile } from 'node:child_process';
import { existsSync } from 'node:fs';
import { CliDiagnostic, parseDiagnosticLines } from './diagnostics';

export interface ToolRun {
	command: string;
	args: string[];
	/** Written to the tool's stdin (UTF-8), then stdin is closed. */
	input?: string;
}

export type ExecResult = { stdout: string; stderr: string; code: number | 'missing' };
export type Exec = (run: ToolRun, cwd: string) => Promise<ExecResult>;

export type ToolStatus = 'ok' | 'stale' | 'missing' | 'failed';

export interface CheckResult {
	status: ToolStatus;
	diagnostics: CliDiagnostic[];
	message: string;
}

/** The generic CLI a fresh checkout has (built by install.sh / install.ps1). `${workspaceFolder}` is expanded by the caller. */
export function defaultNodeLangPath(platform: NodeJS.Platform = process.platform): string {
	return '${workspaceFolder}/Saved/NodeLang/bin/' + (platform === 'win32' ? 'nodelang.exe' : 'nodelang');
}

/** Which nodelang CLI to run: the `nodelang.cliPath` setting; else the project's own build (`Saved/NodeLang/bin`, kept
 *  in step with the library by install.sh); else the copy packaged in the extension (`bin/`, a .vsix install).
 *  In an untrusted workspace (Restricted Mode) nothing inside the workspace runs: VS Code hides a workspace value of
 *  `nodelang.cliPath` (package.json `restrictedConfigurations`), a user value naming `${workspaceFolder}` is ignored,
 *  and the project's build is never looked for. */
export function resolveNodeLangCli(configured: string, folder: string, extensionPath: string, exists: (path: string) => boolean, platform: NodeJS.Platform = process.platform, trusted = true): string {
	const bundled = `${extensionPath}/bin/${platform === 'win32' ? 'nodelang.exe' : 'nodelang'}`;
	if (!trusted) return configured && !configured.includes('${workspaceFolder}') ? configured : bundled;
	if (configured) return expandWorkspace(configured, folder);
	const project = expandWorkspace(defaultNodeLangPath(platform), folder);
	if (exists(project)) return project;
	return exists(bundled) ? bundled : project; // neither: report the project path as missing
}

export function expandWorkspace(path: string, folder: string): string {
	return path.replace(/\$\{workspaceFolder\}/g, folder);
}

export function nodeLangCheck(fileName: string, cli: string): ToolRun {
	return { command: cli, args: ['check', '--json', fileName] };
}

/** `fmt -`: the text in, the formatted text out; no file is touched. */
export function nodeLangFormat(text: string, cli: string): ToolRun {
	return { command: cli, args: ['fmt', '-'], input: text };
}

/** `graph --json -`: the document's dump plus ids and references resolved by the library (nodelang.graph/1). */
export function nodeLangGraph(text: string, cli: string): ToolRun {
	return { command: cli, args: ['graph', '--json', '-'], input: text };
}

export interface Invocation {
	file: string;
	args: string[];
	/** cmd.exe gets one pre-quoted command line. */
	verbatim: boolean;
	/** The script the interpreter runs (checked for existence: an interpreter would report a missing script as a failure). */
	script?: string;
}

/** How Node starts a tool. A .ps1 goes through PowerShell; on Windows a .cmd/.bat goes through cmd.exe, because Node
 *  refuses to spawn batch files without a shell (CVE-2024-27980); anything else is executed directly. */
export function invocation(run: ToolRun, platform: NodeJS.Platform = process.platform): Invocation {
	const lower = run.command.toLowerCase();
	if (lower.endsWith('.ps1')) {
		return {
			file: platform === 'win32' ? 'powershell.exe' : 'pwsh',
			args: ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', run.command, ...run.args],
			verbatim: false,
			script: run.command,
		};
	}
	if (platform === 'win32' && (lower.endsWith('.cmd') || lower.endsWith('.bat'))) {
		const line = [run.command, ...run.args].map((part) => `"${part.replace(/"/g, '""')}"`).join(' ');
		return { file: 'cmd.exe', args: ['/d', '/s', '/c', `"${line}"`], verbatim: true, script: run.command };
	}
	return { file: run.command, args: run.args, verbatim: false };
}

export const nodeExec: Exec = (run, cwd) =>
	new Promise((resolve) => {
		const how = invocation(run);
		if (how.script && !existsSync(how.script)) {
			resolve({ stdout: '', stderr: `ENOENT: ${how.script}`, code: 'missing' });
			return;
		}
		const child = execFile(how.file, how.args, { cwd, maxBuffer: 64 * 1024 * 1024, windowsHide: true, windowsVerbatimArguments: how.verbatim }, (error, stdout, stderr) => {
			if (error && (error as NodeJS.ErrnoException).code === 'ENOENT') resolve({ stdout: '', stderr: String(error.message), code: 'missing' });
			else resolve({ stdout, stderr, code: error ? (typeof error.code === 'number' ? error.code : 1) : 0 });
		});
		// A tool that exits before reading stdin (missing file, usage error) must not crash the host with EPIPE.
		child.stdin?.on('error', () => undefined);
		child.stdin?.end(run.input ?? '');
	});

function isStale(stderr: string): boolean {
	return /stale environment/i.test(stderr);
}

/** Runs one `check --json` style tool: JSON-lines diagnostics on stdout, exit 0 clean / 1 errors. */
export async function runCheck(run: ToolRun, cwd: string, exec: Exec = nodeExec): Promise<CheckResult> {
	const result = await exec(run, cwd);
	if (result.code === 'missing') {
		return { status: 'missing', diagnostics: [], message: `Tool not found: ${run.command}. Build or install it, then run "NodeLang: Re-run Checks".` };
	}
	const { diagnostics, unreadable } = parseDiagnosticLines(result.stdout);
	// Exit 0 and 1 are the tool's verdicts; anything else (or unreadable output) is a broken tool, never a silent pass.
	if ((result.code !== 0 && result.code !== 1) || unreadable.length > 0) {
		return { status: 'failed', diagnostics, message: `${run.command} failed (exit ${result.code}): ${(result.stderr || unreadable.join('\n')).trim()}` };
	}
	if (isStale(result.stderr)) {
		return { status: 'stale', diagnostics, message: result.stderr.trim() };
	}
	return { status: 'ok', diagnostics, message: '' };
}
