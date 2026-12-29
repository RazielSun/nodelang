// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Runs inside VS Code's extension host (run.ts starts it) and drives the real extension on the scratch workspace:
// diagnostics, Format Document, the graph view and navigation. With NODELANG_TEST_PICTURES it redraws the README picture.
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import * as path from 'node:path';
import * as vscode from 'vscode';
import type { RenderReport } from '../../src/graph/panel';

interface GraphState { open: boolean; count: number; report: RenderReport | undefined }

const repository = process.env.NODELANG_TEST_REPOSITORY ?? '';
const workspace = () => vscode.workspace.workspaceFolders![0].uri.fsPath;
const file = (name: string) => path.join(workspace(), name);
const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
const state = async () => (await vscode.commands.executeCommand<GraphState>('nodelang.test.graphState'))!;

async function until<T>(what: string, probe: () => T | undefined | Promise<T | undefined>, timeoutMs = 20000): Promise<T> {
	const end = Date.now() + timeoutMs;
	for (;;) {
		const value = await probe();
		if (value) return value;
		if (Date.now() > end) throw new Error(`timed out waiting for ${what}`);
		await sleep(100);
	}
}

/** The first webview report newer than `after` that passes `ok`. */
function nextReport(after: number, ok: (report: RenderReport) => boolean = () => true): Promise<RenderReport> {
	return until('a graph report', async () => {
		const current = await state();
		return current.report && current.count > after && ok(current.report) ? current.report : undefined;
	});
}

async function open(name: string): Promise<vscode.TextEditor> {
	return vscode.window.showTextDocument(await vscode.workspace.openTextDocument(file(name)), vscode.ViewColumn.One);
}

const lineOf = (document: vscode.TextDocument, prefix: string) => document.getText().split('\n').findIndex((text) => text.startsWith(prefix));

type Step = [string, () => Promise<void>];

const steps: Step[] = [
	['the extension activates and .ng files are NodeLang', async () => {
		const extension = vscode.extensions.getExtension(process.env.NODELANG_TEST_ID ?? '');
		assert.ok(extension, `${process.env.NODELANG_TEST_ID} is installed`);
		await extension.activate();
		assert.equal((extension.exports as { apiVersion: number }).apiVersion, 1);
		assert.equal((await open('quest.ng')).document.languageId, 'nodelang');
		const commands = await vscode.commands.getCommands(true);
		assert.ok(commands.includes('nodelang.showGraph') && commands.includes('nodelang.recheck'));
	}],
	['diagnostics: a broken file has an error on its line, a clean one none', async () => {
		const broken = (await open('broken.ng')).document;
		const found = await until('diagnostics', () => {
			const list = vscode.languages.getDiagnostics(broken.uri);
			return list.length > 0 ? list : undefined;
		});
		assert.equal(found[0].source, 'nodelang');
		assert.equal(found[0].severity, vscode.DiagnosticSeverity.Error);
		assert.match(String(found[0].code), /^NL\d{4}$/);
		assert.ok(found[0].range.start.line >= 1, `on the broken statement (line ${found[0].range.start.line + 1})`);
		await sleep(1000);
		assert.deepEqual(vscode.languages.getDiagnostics(vscode.Uri.file(file('quest.ng'))), []);
	}],
	['diagnostics follow a save', async () => {
		const editor = await open('broken.ng');
		await editor.edit((edit) => edit.replace(new vscode.Range(1, 0, 2, 0), 'b = Box(size: 2)\n'));
		await editor.document.save();
		await until('the diagnostics to clear', () => vscode.languages.getDiagnostics(editor.document.uri).length === 0 || undefined);
	}],
	['Format Document gives the formatter\'s text', async () => {
		const document = (await open('unformatted.ng')).document;
		const edits = await vscode.commands.executeCommand<vscode.TextEdit[]>('vscode.executeFormatDocumentProvider', document.uri, { tabSize: 2, insertSpaces: true });
		assert.ok(edits && edits.length > 0, 'edits returned');
		const workspaceEdit = new vscode.WorkspaceEdit();
		workspaceEdit.set(document.uri, edits);
		await vscode.workspace.applyEdit(workspaceEdit);
		assert.equal(document.getText(), readFileSync(path.join(repository, 'spec', 'fmt', 'header.expected.ng'), 'utf8'));
		await vscode.commands.executeCommand('workbench.action.files.revert');
	}],
	['Show Graph draws the example', async () => {
		await open('quest.ng');
		const before = (await state()).count;
		await vscode.commands.executeCommand('nodelang.showGraph');
		const report = await nextReport(before, (r) => r.boxes > 0);
		assert.equal(report.banner, '', 'no error banner');
		for (const name of ['note', 'key', 'door']) assert.ok(report.labels.includes(name), `the graph shows ${name}`);
		assert.ok(report.edges >= 2, `edges drawn: ${report.edges}`);
	}],
	['a click on a box moves the cursor to its line', async () => {
		await vscode.commands.executeCommand('nodelang.test.graphClick', 'door');
		await until('the cursor on door', () => {
			const editor = vscode.window.visibleTextEditors.find((e) => e.document.fileName === file('quest.ng'));
			return editor && editor.selection.active.line === lineOf(editor.document, 'door') ? true : undefined;
		}, 5000);
	}],
	['an edit redraws; a broken edit keeps the last graph under a banner', async () => {
		const editor = vscode.window.visibleTextEditors.find((e) => e.document.fileName === file('quest.ng'))!;
		const end = editor.document.lineCount;
		let before = (await state()).count;
		await editor.edit((edit) => edit.insert(new vscode.Position(end, 0), 'lamp = Step("Light the lamp", after: door)\n'));
		await nextReport(before, (r) => r.labels.includes('lamp'));
		before = (await state()).count;
		await editor.edit((edit) => edit.insert(new vscode.Position(end + 1, 0), 'oops = Step(\n'));
		const broken = await nextReport(before, (r) => r.banner !== '');
		assert.ok(broken.labels.includes('lamp'), 'the last good graph stays');
		await vscode.commands.executeCommand('workbench.action.files.revert');
	}],
	['navigation: outline, definition, references, rename', async () => {
		const document = (await open('quest.ng')).document;
		const symbols = await vscode.commands.executeCommand<vscode.DocumentSymbol[]>('vscode.executeDocumentSymbolProvider', document.uri);
		assert.deepEqual(symbols.map((s) => s.name), ['note', 'key', 'door']);
		const keyLine = lineOf(document, 'key');
		const use = new vscode.Position(keyLine, document.lineAt(keyLine).text.indexOf('after: note') + 8);
		const definitions = await vscode.commands.executeCommand<vscode.Location[]>('vscode.executeDefinitionProvider', document.uri, use);
		assert.equal(definitions[0]?.range.start.line, lineOf(document, 'note'), 'F12 on a wire lands on the node');
		const references = await vscode.commands.executeCommand<vscode.Location[]>('vscode.executeReferenceProvider', document.uri, new vscode.Position(keyLine, 1));
		assert.ok(references.length >= 2, `references to key: ${references.length}`);
		const rename = await vscode.commands.executeCommand<vscode.WorkspaceEdit>('vscode.executeDocumentRenameProvider', document.uri, new vscode.Position(keyLine, 1), 'brass_key');
		assert.equal(rename.get(document.uri).length, 2, 'the declaration and its one use');
		const blocks = await vscode.workspace.openTextDocument(file('blocks.ng'));
		const nested = await vscode.commands.executeCommand<vscode.DocumentSymbol[]>('vscode.executeDocumentSymbolProvider', blocks.uri);
		assert.ok(nested.some((s) => s.children.length > 0), 'blocks nest in the outline');
	}],
];

/** The README picture: the example beside its graph, nothing else of the window (Chrome DevTools on the workbench). */
async function takePicture(): Promise<void> {
	const settings = vscode.workspace.getConfiguration();
	for (const [key, value] of Object.entries({ 'breadcrumbs.enabled': false, 'editor.minimap.enabled': false, 'editor.wordWrap': 'on', 'workbench.statusBar.visible': false, 'workbench.activityBar.location': 'hidden', 'workbench.editor.showTabs': 'none' })) {
		await settings.update(key, value, vscode.ConfigurationTarget.Global);
	}
	await vscode.commands.executeCommand('workbench.action.closeSidebar');
	await vscode.commands.executeCommand('workbench.action.closeAuxiliaryBar');
	await vscode.window.showTextDocument(await vscode.workspace.openTextDocument(path.join(repository, 'examples', 'quest.ng')), vscode.ViewColumn.One);
	const before = (await state()).count;
	await vscode.commands.executeCommand('nodelang.showGraph');
	await nextReport(before, (r) => r.labels.includes('door'));
	await sleep(1500);
	const size = { width: 1440, height: 260 }, titleBar = 36;
	const targets = (await (await fetch(`http://127.0.0.1:${process.env.NODELANG_TEST_DEVTOOLS_PORT}/json`)).json()) as { type: string; url: string; webSocketDebuggerUrl: string }[];
	const page = targets.find((target) => target.type === 'page' && target.url.includes('workbench'));
	if (!page) throw new Error('no workbench page on the DevTools port');
	const socket = new WebSocket(page.webSocketDebuggerUrl);
	const data = await new Promise<string>((resolve, reject) => {
		const send = (id: number, method: string, params: object) => socket.send(JSON.stringify({ id, method, params }));
		socket.onopen = async () => {
			send(2, 'Emulation.setDeviceMetricsOverride', { ...size, deviceScaleFactor: 1, mobile: false });
			await sleep(1000);
			await vscode.commands.executeCommand('nodelang.test.graphFit');
			await sleep(500);
			send(1, 'Page.captureScreenshot', { format: 'png', clip: { x: 0, y: titleBar, width: size.width, height: size.height - titleBar, scale: 1 } });
		};
		socket.onmessage = (event) => {
			const reply = JSON.parse(String(event.data)) as { id?: number; result?: { data: string }; error?: { message: string } };
			if (reply.id === 1) reply.result ? resolve(reply.result.data) : reject(new Error(reply.error?.message ?? 'screenshot failed'));
		};
		socket.onerror = () => reject(new Error('DevTools socket error'));
	});
	socket.close();
	writeFileSync(path.join(repository, 'docs', 'images', 'graph.png'), Buffer.from(data, 'base64'));
	console.log('  saved docs/images/graph.png');
}

export async function run(): Promise<void> {
	if (process.env.NODELANG_TEST_PICTURES) return takePicture();
	const failures: string[] = [];
	for (const [name, step] of steps) {
		try {
			await step();
			console.log(`  ok    ${name}`);
		} catch (error) {
			failures.push(name);
			console.log(`  FAIL  ${name}\n        ${error instanceof Error ? error.message : String(error)}`);
		}
	}
	console.log(`editor suite${process.env.NODELANG_TEST_PACKAGED ? ' (packaged)' : ''}: ${steps.length - failures.length} passed, ${failures.length} failed`);
	if (failures.length > 0) throw new Error(`${failures.length} step(s) failed`);
}
