// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Starts a real VS Code (downloaded by @vscode/test-electron, cached in .vscode-test/) on a scratch workspace made from
// this repository's examples, with the extension loaded, and runs suite.ts in its extension host. run_editor_tests.sh
// builds the CLI and compiles this file first.
//   node out/test/editor/run.js [--packaged <file.vsix> | --pictures]
//     --packaged  install the .vsix into an empty profile and test that, with the nodelang tool it carries
//     --pictures  redraw docs/images/graph.png instead of testing
// Environment: NODELANG_CLI, the tool the source run uses (written to the user settings as nodelang.cliPath).
import { spawnSync } from 'node:child_process';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import * as path from 'node:path';
import { downloadAndUnzipVSCode, resolveCliArgsFromVSCodeExecutablePath, runTests } from '@vscode/test-electron';

const extension = path.resolve(__dirname, '..', '..', '..');
const repository = path.resolve(extension, '..', '..');

function freePort(): Promise<number> {
	return new Promise((resolve, reject) => {
		const server = createServer();
		server.listen(0, '127.0.0.1', () => {
			const port = (server.address() as { port: number }).port;
			server.close(() => resolve(port));
		});
		server.on('error', reject);
	});
}

/** The files the suite opens, copied so that it may edit and save them. */
function makeWorkspace(root: string): string {
	const workspace = path.join(root, 'workspace');
	mkdirSync(workspace, { recursive: true });
	copyFileSync(path.join(repository, 'examples', 'quest.ng'), path.join(workspace, 'quest.ng'));
	copyFileSync(path.join(repository, 'spec', 'fmt', 'header.in.ng'), path.join(workspace, 'unformatted.ng'));
	copyFileSync(path.join(repository, 'spec', 'corpus', 'blocks.ng'), path.join(workspace, 'blocks.ng'));
	writeFileSync(path.join(workspace, 'broken.ng'), 'a = Box(size: 1)\nb = Box(size: \n');
	return workspace;
}

async function main(): Promise<void> {
	const args = process.argv.slice(2);
	const packaged = args[0] === '--packaged' ? path.resolve(args[1] ?? '') : undefined;
	const pictures = args[0] === '--pictures';
	const root = mkdtempSync(path.join(tmpdir(), 'nodelang-vscode-'));
	const userData = path.join(root, 'user');
	const extensionsDir = path.join(root, 'extensions');
	const vscodeExecutable = await downloadAndUnzipVSCode({ cachePath: path.join(extension, '.vscode-test') });
	const settings: Record<string, unknown> = { 'workbench.startupEditor': 'none', 'git.enabled': false };
	if (packaged) {
		const [cli, ...cliArgs] = resolveCliArgsFromVSCodeExecutablePath(vscodeExecutable);
		const install = spawnSync(cli, [...cliArgs, `--user-data-dir=${userData}`, `--extensions-dir=${extensionsDir}`, '--install-extension', packaged], { encoding: 'utf8', shell: process.platform === 'win32' });
		if (install.status !== 0) throw new Error(`installing ${packaged} failed: ${install.stdout}${install.stderr}`);
	} else {
		if (!process.env.NODELANG_CLI) throw new Error('NODELANG_CLI is not set (run run_editor_tests.sh)');
		settings['nodelang.cliPath'] = process.env.NODELANG_CLI;
	}
	mkdirSync(path.join(userData, 'User'), { recursive: true });
	writeFileSync(path.join(userData, 'User', 'settings.json'), JSON.stringify(settings, null, 2));
	const port = await freePort();
	const manifest = JSON.parse(readFileSync(path.join(extension, 'package.json'), 'utf8')) as { publisher: string; name: string };
	await runTests({
		vscodeExecutablePath: vscodeExecutable,
		// A packaged run still needs a development extension for the test host: an empty one.
		extensionDevelopmentPath: packaged ? path.join(__dirname, '..', '..', '..', 'test', 'editor', 'host') : extension,
		extensionTestsPath: path.join(__dirname, 'suite'),
		extensionTestsEnv: {
			NODELANG_EXTENSION_TEST: '1',
			NODELANG_TEST_ID: `${manifest.publisher}.${manifest.name}`,
			NODELANG_TEST_REPOSITORY: repository,
			NODELANG_TEST_DEVTOOLS_PORT: String(port),
			NODELANG_TEST_PICTURES: pictures ? '1' : '',
			NODELANG_TEST_PACKAGED: packaged ? '1' : '',
		},
		launchArgs: [
			pictures ? repository : makeWorkspace(root),
			`--user-data-dir=${userData}`,
			`--extensions-dir=${extensionsDir}`,
			'--disable-workspace-trust',
			'--skip-welcome',
			'--skip-release-notes',
			`--remote-debugging-port=${port}`,
		],
	});
}

main().catch((error) => {
	console.error(error instanceof Error ? error.message : error);
	process.exit(1);
});
