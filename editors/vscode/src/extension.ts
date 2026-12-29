// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import { existsSync } from 'node:fs';
import * as path from 'node:path';
import * as vscode from 'vscode';
import { NodeLangApi } from './api';
import { Checker, CheckerRegistry } from './checkers';
import { toRange } from './diagnostics';
import { GraphPanel } from './graph/panel';
import { GraphProvider } from './graph/provider';
import { DialectProfile } from './graph/profile';
import { ProfileScan, scanProfiles } from './graph/profiles';
import { AnalysisCache } from './analysisCache';
import { renameRanges } from './graph/edits';
import { toTextRange } from './navigation';
import { definitionOf, nodeAt, OutlineSymbol, outline, referencesTo, TextRange } from './navigation';
import { completionContext, completions, DialectSchema, dialectOf, hoverText } from './schema';
import { CheckScheduler } from './scheduler';
import { CheckResult, nodeExec, resolveNodeLangCli, nodeLangCheck, nodeLangFormat, runCheck } from './tools';

let diagnostics: vscode.DiagnosticCollection;
let status: vscode.StatusBarItem;
let scheduler: CheckScheduler;
let checkers: CheckerRegistry;
const problems = new Map<string, CheckResult>();
const notified = new Set<string>();

function folderFor(uri: vscode.Uri): string {
	return vscode.workspace.getWorkspaceFolder(uri)?.uri.fsPath ?? path.dirname(uri.fsPath);
}

let extensionPath = '';

function nodeLangCli(folder: string): string {
	const configured = vscode.workspace.getConfiguration('nodelang').get<string>('cliPath', '');
	return resolveNodeLangCli(configured, folder, extensionPath, existsSync, process.platform, vscode.workspace.isTrusted);
}

/** The exported runTool: dialect tools live in the workspace, so Restricted Mode runs none of them. */
const runTool: NodeLangApi['runTool'] = (run, cwd) =>
	vscode.workspace.isTrusted ? nodeExec(run, cwd) : Promise.resolve({ stdout: '', stderr: `Restricted Mode: ${run.command} is not run in an untrusted workspace.`, code: 'missing' });

const generic: Checker = {
	source: 'nodelang',
	matches: (fileName) => fileName.endsWith('.ng'),
	command: (fileName, folder) => nodeLangCheck(fileName, nodeLangCli(folder)),
};

function updateStatus(): void {
	const broken = [...problems.values()].filter((result) => result.status !== 'ok');
	if (broken.length === 0) {
		status.text = '$(check) NodeLang';
		status.tooltip = 'NodeLang checks run on the native tools.';
		status.backgroundColor = undefined;
		return;
	}
	const worst = broken.find((result) => result.status === 'missing' || result.status === 'failed') ?? broken[0];
	status.text = worst.status === 'stale' ? '$(warning) NodeLang: stale environment' : '$(error) NodeLang: tool problem';
	status.tooltip = worst.message;
	status.backgroundColor = new vscode.ThemeColor(worst.status === 'stale' ? 'statusBarItem.warningBackground' : 'statusBarItem.errorBackground');
}

function wantsCheck(document: vscode.TextDocument): boolean {
	return document.uri.scheme === 'file' && checkers.find(document.fileName) !== undefined;
}

function request(document: vscode.TextDocument): void {
	if (wantsCheck(document)) scheduler.request(document.fileName);
}

async function check(document: vscode.TextDocument): Promise<void> {
	const checker = checkers.find(document.fileName);
	if (!checker || document.uri.scheme !== 'file') return;
	if (checker !== generic && !vscode.workspace.isTrusted) return; // a dialect's tool is the workspace's: Restricted Mode runs none
	const folder = folderFor(document.uri);
	const result = checker.run ? await checker.run(document.fileName, folder) : await runCheck(checker.command(document.fileName, folder), folder);
	problems.set(document.fileName, result);
	const lines = document.getText().split(/\r?\n/);
	diagnostics.set(
		document.uri,
		result.diagnostics.map((item) => {
			const range = toRange(item, lines);
			const diagnostic = new vscode.Diagnostic(
				new vscode.Range(range.line, range.start, range.line, range.end),
				item.message,
				item.severity === 'error' ? vscode.DiagnosticSeverity.Error : vscode.DiagnosticSeverity.Warning,
			);
			diagnostic.code = item.code;
			diagnostic.source = checker.source;
			return diagnostic;
		}),
	);
	if (result.status !== 'ok' && !notified.has(result.status + result.message)) {
		notified.add(result.status + result.message);
		const show = result.status === 'stale' ? vscode.window.showWarningMessage : vscode.window.showErrorMessage;
		void show(`NodeLang: ${result.message}`);
	}
	updateStatus();
}

async function checkFile(fileName: string): Promise<void> {
	const document = vscode.workspace.textDocuments.find((open) => open.fileName === fileName);
	if (document) await check(document);
}

/** `nodelang fmt -`: the editor text through stdin, the formatted text back on stdout. */
async function format(document: vscode.TextDocument): Promise<vscode.TextEdit[]> {
	const folder = folderFor(document.uri);
	const before = document.getText();
	const result = await nodeExec(nodeLangFormat(before, nodeLangCli(folder)), folder);
	if (result.code !== 0) {
		void vscode.window.showErrorMessage(`NodeLang: format failed (${result.code === 'missing' ? 'nodelang CLI not found' : `exit ${result.code}: ${result.stderr.trim()}`}).`);
		return [];
	}
	if (result.stdout === before) return [];
	return [vscode.TextEdit.replace(new vscode.Range(document.positionAt(0), document.positionAt(before.length)), result.stdout)];
}

const symbolKind: Record<OutlineSymbol['kind'], vscode.SymbolKind> = {
	node: vscode.SymbolKind.Function,
	block: vscode.SymbolKind.Namespace,
	any: vscode.SymbolKind.Event,
	param: vscode.SymbolKind.Constant,
	input: vscode.SymbolKind.Variable,
	output: vscode.SymbolKind.Variable,
};

const toRangeVs = (r: TextRange) => new vscode.Range(r.line, r.start, r.line, r.end);

function toSymbol(symbol: OutlineSymbol, document: vscode.TextDocument): vscode.DocumentSymbol {
	const end = Math.min(symbol.range.endLine, document.lineCount - 1);
	const range = new vscode.Range(symbol.range.startLine, 0, end, document.lineAt(end).text.length);
	const selection = toRangeVs(symbol.selection);
	const result = new vscode.DocumentSymbol(symbol.name, symbol.detail, symbolKind[symbol.kind], range.contains(selection) ? range : range.union(selection), selection);
	result.children = symbol.children.map((child) => toSymbol(child, document));
	return result;
}

/** Outline, go to definition and find references on every .ng language (NodeLang and its dialects): what the library
 *  resolved, through the shared analysis. A missing CLI gives nothing, never a guess. */
/** Completion of statement types and argument keys, and hover on them, from the file's dialect schema. */
function registerSchemaHelp(context: vscode.ExtensionContext, schemaFor: (document: vscode.TextDocument) => DialectSchema | undefined): void {
	const selector: vscode.DocumentSelector = { language: 'nodelang', scheme: 'file' };
	const before = (document: vscode.TextDocument, position: vscode.Position) => document.getText(new vscode.Range(new vscode.Position(0, 0), position));
	context.subscriptions.push(
		vscode.languages.registerCompletionItemProvider(selector, {
			provideCompletionItems(document, position) {
				const schema = document.lineCount > 0 ? schemaFor(document) : undefined;
				const where = schema && completionContext(before(document, position));
				if (!schema || !where) return [];
				return completions(schema, where).map((entry) => {
					const item = new vscode.CompletionItem(entry.label, entry.kind === 'type' ? vscode.CompletionItemKind.Class : vscode.CompletionItemKind.Property);
					item.detail = entry.detail;
					if (entry.kind === 'key') item.insertText = `${entry.label}: `;
					return item;
				});
			},
		}, '(', ',', ' '),
		vscode.languages.registerHoverProvider(selector, {
			provideHover(document, position) {
				const schema = schemaFor(document);
				const after = document.lineAt(position.line).text.slice(position.character);
				const text = schema && hoverText(schema, before(document, position), after);
				return text ? new vscode.Hover(new vscode.MarkdownString(text)) : undefined;
			},
		}),
	);
}

function registerNavigation(context: vscode.ExtensionContext, analysis: AnalysisCache): void {
	const selector: vscode.DocumentSelector = [{ language: 'nodelang', scheme: 'file' }, { language: 'directorlab', scheme: 'file' }];
	const lines = (document: vscode.TextDocument) => document.getText().split(/\r?\n/);
	context.subscriptions.push(
		vscode.languages.registerDocumentSymbolProvider(selector, {
			async provideDocumentSymbols(document) {
				const graph = await analysis.graph(document);
				return graph ? outline(graph, lines(document)).map((symbol) => toSymbol(symbol, document)) : [];
			},
		}),
		vscode.languages.registerDefinitionProvider(selector, {
			async provideDefinition(document, position) {
				const graph = await analysis.graph(document);
				const node = graph && nodeAt(graph, lines(document), position.line, position.character);
				return node && node.path.length + node.span.line > 0 ? new vscode.Location(document.uri, toRangeVs(definitionOf(node, lines(document)))) : undefined;
			},
		}),
		vscode.languages.registerReferenceProvider(selector, {
			async provideReferences(document, position, refContext) {
				const graph = await analysis.graph(document);
				const node = graph && nodeAt(graph, lines(document), position.line, position.character);
				if (!graph || !node) return [];
				return referencesTo(graph, lines(document), node.id, refContext.includeDeclaration).map((range) => new vscode.Location(document.uri, toRangeVs(range)));
			},
		}),
		vscode.languages.registerRenameProvider(selector, {
			async prepareRename(document, position) {
				const graph = await analysis.graph(document);
				const node = graph && nodeAt(graph, lines(document), position.line, position.character);
				if (!node || node.path.length === 0) throw new Error('Only statement names can be renamed.');
				const range = document.getWordRangeAtPosition(position, /[A-Za-z_][A-Za-z0-9_-]*/);
				return range ?? toRangeVs(definitionOf(node, lines(document)));
			},
			async provideRenameEdits(document, position, newName) {
				const graph = await analysis.graph(document);
				const node = graph && nodeAt(graph, lines(document), position.line, position.character);
				if (!graph || !node) throw new Error('Nothing to rename here.');
				const result = renameRanges(graph, node.id, newName);
				if (!result.ok) throw new Error(result.reason);
				const all = lines(document);
				const edit = new vscode.WorkspaceEdit();
				for (const r of result.ranges) edit.replace(document.uri, toRangeVs(toTextRange(r, all)), newName);
				return edit;
			},
		}),
		vscode.workspace.onDidCloseTextDocument((document) => analysis.forget(document)),
	);
}

export function activate(context: vscode.ExtensionContext): NodeLangApi {
	extensionPath = context.extensionPath;
	diagnostics = vscode.languages.createDiagnosticCollection('nodelang');
	checkers = new CheckerRegistry(generic);
	scheduler = new CheckScheduler(checkFile, (fileName) => checkers.find(fileName)?.heavy === true);
	status = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 0);
	status.show();
	updateStatus();
	context.subscriptions.push(
		diagnostics,
		status,
		vscode.workspace.onDidOpenTextDocument(request),
		vscode.workspace.onDidSaveTextDocument(request),
		vscode.workspace.onDidCloseTextDocument((document) => {
			scheduler.cancel(document.fileName);
			diagnostics.delete(document.uri);
			problems.delete(document.fileName);
			updateStatus();
		}),
		vscode.commands.registerCommand('nodelang.recheck', () => { notified.clear(); vscode.workspace.textDocuments.forEach(request); }),
		// Trust changes which CLI runs (resolveNodeLangCli): check again with the workspace's own tools.
		vscode.workspace.onDidGrantWorkspaceTrust(() => { notified.clear(); vscode.workspace.textDocuments.forEach(request); }),
		vscode.languages.registerDocumentFormattingEditProvider({ language: 'nodelang', scheme: 'file' }, { provideDocumentFormattingEdits: format }),
	);
	// Dialect profiles come from installed extensions' package.json; rescanned when extensions change.
	let scan: ProfileScan | undefined;
	const reported = new Set<string>();
	const dialects = (): ProfileScan => {
		scan ??= scanProfiles(vscode.extensions.all);
		for (const problem of scan.problems) {
			if (reported.has(problem)) continue;
			reported.add(problem);
			void vscode.window.showWarningMessage(`NodeLang graph: ${problem}`);
		}
		return scan;
	};
	const profiles = (): Map<string, DialectProfile> => dialects().profiles;
	registerSchemaHelp(context, (document) => dialects().schemas.get(dialectOf(document.lineAt(0).text)));
	context.subscriptions.push(vscode.extensions.onDidChange(() => (scan = undefined)));
	const providers: GraphProvider[] = [];
	const providerFor = (document: vscode.TextDocument) => providers.find((provider) => provider.matches(document.fileName));
	const graphAccepts = (document: vscode.TextDocument) => document.uri.scheme === 'file' && (document.fileName.endsWith('.ng') || providerFor(document) !== undefined);
	const analysis = new AnalysisCache((document) => nodeLangCli(folderFor(document.uri)), (document) => folderFor(document.uri));
	registerNavigation(context, analysis);
	const graph = new GraphPanel(context.extensionUri, {
		analysis,
		state: context.workspaceState,
		cliFor: (document) => nodeLangCli(folderFor(document.uri)),
		folderFor: (document) => folderFor(document.uri),
		// Any .ng file: a dialect's provider may register a moment after its file opens (activation is async).
		accepts: graphAccepts,
		providerFor,
		profileFor: (dialect) => profiles().get(dialect),
	});
	// In-VS Code tests only: read what the webview drew, click a box. Not contributed, not in a menu.
	if (process.env.NODELANG_EXTENSION_TEST === '1') {
		context.subscriptions.push(
			vscode.commands.registerCommand('nodelang.test.graphState', () => ({ open: graph.isOpen, count: graph.reportCount, report: graph.lastReport })),
			vscode.commands.registerCommand('nodelang.test.graphClick', (id: string) => graph.testClick(id)),
			vscode.commands.registerCommand('nodelang.test.graphFold', (id: string) => graph.testFold(id)),
			vscode.commands.registerCommand('nodelang.test.graphFit', () => graph.testFit()),
			vscode.commands.registerCommand('nodelang.test.graphMove', (id: string, dx: number, dy: number) => graph.testMove(id, dx, dy)),
			vscode.commands.registerCommand('nodelang.test.graphConnect', (from: string, to: string) => graph.testConnect(from, to)),
			vscode.commands.registerCommand('nodelang.test.graphOffsets', () => graph.offsets()),
			vscode.commands.registerCommand('nodelang.test.graphResetLayout', () => graph.resetLayout()),
		);
	}
	context.subscriptions.push(
		graph,
		vscode.commands.registerCommand('nodelang.showGraph', () => {
			const editor = vscode.window.activeTextEditor;
			if (editor && graphAccepts(editor.document)) graph.show(editor.document);
			else void vscode.window.showInformationMessage('NodeLang: open a .ng file first.');
		}),
	);
	vscode.workspace.textDocuments.forEach(request);
	return {
		apiVersion: 1,
		registerChecker(checker) {
			const unregister = checkers.register(checker);
			vscode.workspace.textDocuments.forEach(request);
			return unregister;
		},
		runTool,
		analysis: (document) => analysis.graph(document),
		registerGraphProvider(provider) {
			providers.push(provider);
			graph.providersChanged();
			return () => {
				providers.splice(providers.indexOf(provider), 1);
				graph.providersChanged();
			};
		},
	};
}

export function deactivate(): void {}
