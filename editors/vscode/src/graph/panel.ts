// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// The graph view: one webview beside the editor that follows the active NodeLang file. Read-only (owner, Q-G1):
// a click on a box or an edge reveals its line; the cursor highlights the box it is in. Refreshes 300 ms after the
// last edit (Q-G5); a half-typed file keeps the last good graph under an error banner. Auto-layout only (Q-G4).
import { randomBytes } from 'node:crypto';
import * as vscode from 'vscode';
import { buildGraph, defaultFolded, GraphModel, nodeAtLine } from './model';
import { applyProfile, DialectProfile, profileFolded } from './profile';
import { layoutGraph, PlacedGraph } from './layout';
import { GraphProvider } from './provider';
import { AnalysisCache } from '../analysisCache';
import { GraphDump } from './dump';
import { addTransition } from './edits';

const refreshDelayMs = 300;

export interface GraphPanelHost {
	cliFor(document: vscode.TextDocument): string;
	folderFor(document: vscode.TextDocument): string;
	/** Which documents the graph follows (NodeLang language today; dialects later). */
	accepts(document: vscode.TextDocument): boolean;
	/** The registered graph provider for a file, if any. */
	providerFor(document: vscode.TextDocument): GraphProvider | undefined;
	/** The shared per-version analysis (navigation uses the same results). */
	analysis: AnalysisCache;
	/** Personal state that is not the file's: box positions per file (VS Code workspace state). */
	state: vscode.Memento;
	/** The installed dialect profile for a header's dialect, if any. */
	profileFor(dialect: string): DialectProfile | undefined;
}

/** The webview's own count of what it drew (media/graph.js report()); read by the in-VS Code tests. */
export interface RenderReport {
	title: string;
	boxes: number;
	blocks: number;
	edges: number;
	labels: string[];
	banner: string;
	current: string | null;
	scale: number;
	coverage: number;
	labelOverlaps: number;
	side: { sections: number; items: number; current: string | null } | null;
}

export class GraphPanel implements vscode.Disposable {
	/** The last report and how many have arrived, so a test can wait for the next one. */
	lastReport: RenderReport | undefined;
	reportCount = 0;
	private panel: vscode.WebviewPanel | undefined;
	private document: vscode.TextDocument | undefined;
	private model: GraphModel | undefined;
	private lastGood: PlacedGraph | undefined;
	private reads = false;
	/** The analysis and text version the shown generic graph was built from (edits are computed against them). */
	private source: { graph: GraphDump; version: number; text: string } | undefined;
	/** Show what the dialect profile hides and inlines (the generic view). */
	private raw = false;
	/** Folded blocks of the followed document; undefined until its first graph picks the defaults. */
	private folded: Set<string> | undefined;
	private timer: ReturnType<typeof setTimeout> | undefined;
	private generation = 0;
	private readonly subscriptions: vscode.Disposable[] = [];

	constructor(private readonly extensionUri: vscode.Uri, private readonly host: GraphPanelHost) {
		this.subscriptions.push(
			vscode.window.onDidChangeActiveTextEditor((editor) => {
				if (this.panel && editor && this.host.accepts(editor.document) && editor.document !== this.document) this.follow(editor.document);
			}),
			vscode.workspace.onDidChangeTextDocument((event) => {
				if (this.panel && event.document === this.document && this.host.providerFor(event.document)?.refresh !== 'save') this.schedule();
			}),
			vscode.workspace.onDidSaveTextDocument((document) => {
				if (this.panel && document === this.document && this.host.providerFor(document)?.refresh === 'save') void this.refresh();
			}),
			vscode.window.onDidChangeTextEditorSelection((event) => {
				if (this.panel && event.textEditor.document === this.document) this.highlight(event.selections[0].active.line + 1);
			}),
		);
	}

	get isOpen(): boolean {
		return this.panel !== undefined;
	}

	/** A dialect registered or dropped its graph provider: rebuild what is shown with the new owner. */
	providersChanged(): void {
		if (!this.panel || !this.document) return;
		this.lastGood = undefined;
		this.folded = undefined;
		void this.refresh();
	}

	/** Test hooks: the same as dragging a box, and Shift-dragging from one box to another. */
	testMove(id: string, dx: number, dy: number): Promise<void> {
		return this.move(id, dx, dy);
	}

	testConnect(from: string, to: string): Promise<string | undefined> {
		return this.connect(from, to);
	}

	/** Test hook: the same as a click on a box's ▸ / ▾. */
	testFold(id: string): void {
		this.onMessage({ type: 'fold', id });
	}

	/** Test hook: a click on Fit. */
	testFit(): void {
		void this.panel?.webview.postMessage({ type: 'testFit' });
	}

	/** Test hook: a DOM click on a box inside the webview. */
	testClick(id: string): void {
		void this.panel?.webview.postMessage({ type: 'testClick', id });
	}

	show(document: vscode.TextDocument): void {
		if (!this.panel) {
			this.panel = vscode.window.createWebviewPanel('nodelangGraph', 'NodeLang Graph', { viewColumn: vscode.ViewColumn.Beside, preserveFocus: true }, {
				enableScripts: true,
				retainContextWhenHidden: true,
				localResourceRoots: [vscode.Uri.joinPath(this.extensionUri, 'media')],
			});
			this.panel.webview.html = this.html(this.panel.webview);
			this.panel.webview.onDidReceiveMessage((message) => this.onMessage(message));
			this.panel.onDidDispose(() => {
				this.panel = undefined;
				this.document = undefined;
				this.lastGood = undefined;
			});
		} else {
			this.panel.reveal(vscode.ViewColumn.Beside, true);
		}
		this.follow(document);
	}

	dispose(): void {
		this.panel?.dispose();
		for (const subscription of this.subscriptions) subscription.dispose();
	}

	private follow(document: vscode.TextDocument): void {
		this.document = document;
		this.lastGood = undefined;
		this.folded = undefined;
		if (this.panel) this.panel.title = `Graph: ${vscode.workspace.asRelativePath(document.uri, false).split('/').pop()}`;
		void this.refresh();
	}

	private schedule(): void {
		if (this.timer) clearTimeout(this.timer);
		this.timer = setTimeout(() => void this.refresh(), refreshDelayMs);
	}

	private async refresh(): Promise<void> {
		const document = this.document;
		if (!document || !this.panel) return;
		const generation = ++this.generation;
		const provider = this.host.providerFor(document);
		// A provider that reads the file from disk gets NodeLang's dump of the same saved text.
		const text = provider?.refresh === 'save' ? (await vscode.workspace.fs.readFile(document.uri)).toString() : document.getText();
		const fetched = await this.host.analysis.analyzeText(document, text);
		if (generation !== this.generation || !this.panel) return;
		if (fetched.status !== 'ok') {
			void this.panel.webview.postMessage({ type: 'error', message: fetched.message });
			return;
		}
		const title = vscode.workspace.asRelativePath(document.uri, false);
		if (provider) {
			void this.panel.webview.postMessage({ type: 'busy', message: `${provider.id}: building the graph…` });
			const built = await provider.build({ fileName: document.fileName, folder: this.host.folderFor(document), dump: fetched.graph.dump });
			if (generation !== this.generation || !this.panel) return;
			if (built.status !== 'ok') {
				const errors = built.errors && built.errors.length > 0 ? built.errors : [{ line: 0, message: built.message }];
				if (this.lastGood) void this.panel.webview.postMessage({ type: 'graph', graph: this.lastGood, errors, stale: true });
				else void this.panel.webview.postMessage({ type: 'error', message: errors.map((e) => (e.line ? `Line ${e.line}: ${e.message}` : e.message)).join('  ·  ') });
				return;
			}
			const model = { ...built.model, title };
			this.model = model;
			this.folded ??= new Set(built.folded ?? defaultFolded(model));
			const placed = await layoutGraph(model, { reads: this.reads, folded: this.folded, offsets: this.offsets() });
			if (generation !== this.generation || !this.panel) return;
			this.lastGood = placed;
			void this.panel.webview.postMessage({ type: 'graph', graph: placed, errors: [], stale: false, reads: this.reads, readCount: 0, dialect: provider.id, profiled: false, raw: false, panel: built.panel ?? null, editable: false });
			return;
		}
		const model = buildGraph(fetched.graph, title);
		this.source = { graph: fetched.graph, version: document.version, text };
		// A file mid-edit parses with errors: keep drawing the last good graph and say where it broke.
		if (model.errors.length > 0 && this.lastGood) {
			void this.panel.webview.postMessage({ type: 'graph', graph: this.lastGood, errors: model.errors, stale: true });
			return;
		}
		const profile = this.raw ? undefined : this.host.profileFor(model.dialect);
		const shown = profile ? applyProfile(model, profile) : model;
		this.model = shown;
		this.folded ??= new Set((profile && profileFolded(model, profile)) ?? defaultFolded(model));
		const placed = await layoutGraph(shown, { reads: this.reads, folded: this.folded, offsets: this.offsets() });
		if (generation !== this.generation || !this.panel) return;
		if (model.errors.length === 0) this.lastGood = placed;
		void this.panel.webview.postMessage({ type: 'graph', graph: placed, errors: model.errors, stale: false, reads: this.reads, readCount: shown.edges.filter((edge) => edge.kind === 'read').length, dialect: model.dialect, profiled: this.host.profileFor(model.dialect) !== undefined, raw: this.raw, panel: null, editable: true });
	}

	private layoutKey(): string {
		return `nodelang.layout:${this.document ? vscode.workspace.asRelativePath(this.document.uri, false) : ''}`;
	}

	/** This file's moved boxes (personal: workspace state, never the file — AniMantis forbids `@pos`). */
	offsets(): Record<string, { dx: number; dy: number }> {
		return this.host.state.get<Record<string, { dx: number; dy: number }>>(this.layoutKey(), {});
	}

	private async move(id: string, dx: number, dy: number): Promise<void> {
		const all = { ...this.offsets() };
		const prev = all[id] ?? { dx: 0, dy: 0 };
		all[id] = { dx: prev.dx + dx, dy: prev.dy + dy };
		await this.host.state.update(this.layoutKey(), all);
		this.lastGood = undefined;
		await this.refresh();
	}

	async resetLayout(): Promise<void> {
		await this.host.state.update(this.layoutKey(), undefined);
		this.lastGood = undefined;
		await this.refresh();
	}

	/** `from -> to` into the source, only if the document is still the version the graph shows. */
	async connect(from: string, to: string): Promise<string | undefined> {
		const document = this.document;
		const source = this.source;
		if (!document || !source) return 'no graph';
		if (document.version !== source.version || document.getText() !== source.text) return 'the file changed since the graph was drawn; try again';
		const result = addTransition(source.graph, source.text.split(/\r?\n/), from, to);
		if (!result.ok) {
			void vscode.window.showWarningMessage(`NodeLang graph: ${result.reason}.`);
			return result.reason;
		}
		const edit = new vscode.WorkspaceEdit();
		edit.insert(document.uri, new vscode.Position(result.line, 0), result.text);
		return (await vscode.workspace.applyEdit(edit)) ? undefined : 'the edit was refused';
	}

	private highlight(line: number): void {
		const node = this.model ? nodeAtLine(this.model, line) : undefined;
		void this.panel?.webview.postMessage({ type: 'highlight', id: node?.id ?? null });
	}

	private onMessage(message: { type: string; line?: number; on?: boolean; id?: string; dx?: number; dy?: number; from?: string; to?: string }): void {
		if (message.type === 'moved' && typeof message.id === 'string' && Number.isFinite(message.dx) && Number.isFinite(message.dy)) {
			void this.move(message.id, message.dx!, message.dy!);
			return;
		}
		if (message.type === 'connect' && typeof message.from === 'string' && typeof message.to === 'string') {
			void this.connect(message.from, message.to);
			return;
		}
		if (message.type === 'resetLayout') {
			void this.resetLayout();
			return;
		}
		if (message.type === 'rendered') {
			this.lastReport = message as unknown as RenderReport;
			this.reportCount++;
			return;
		}
		if (message.type === 'reveal' && typeof message.line === 'number' && message.line > 0 && this.document) {
			const position = new vscode.Position(message.line - 1, 0);
			void vscode.window.showTextDocument(this.document, { viewColumn: vscode.ViewColumn.One, selection: new vscode.Range(position, position), preserveFocus: false });
		} else if (message.type === 'reads') {
			this.reads = message.on === true;
			this.lastGood = undefined;
			void this.refresh();
		} else if (message.type === 'raw') {
			this.raw = message.on === true;
			this.lastGood = undefined;
			this.folded = undefined;
			void this.refresh();
		} else if (message.type === 'fold' && typeof message.id === 'string' && this.folded) {
			if (!this.folded.delete(message.id)) this.folded.add(message.id);
			this.lastGood = undefined;
			void this.refresh();
		} else if (message.type === 'ready') {
			void this.refresh();
		}
	}

	private html(webview: vscode.Webview): string {
		const nonce = randomBytes(16).toString('base64');
		const media = (file: string) => webview.asWebviewUri(vscode.Uri.joinPath(this.extensionUri, 'media', file));
		return `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src ${webview.cspSource}; script-src 'nonce-${nonce}';">
<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="stylesheet" href="${media('graph.css')}">
<title>NodeLang Graph</title>
</head>
<body>
<header id="bar">
	<span id="title"></span>
	<button id="fit" title="Fit the whole graph">Fit</button>
	<button id="resetLayout" title="Forget your moved boxes for this file (they are kept per workspace, not in the file)">Reset layout</button>
	<label title="Edges for names read inside expressions"><input type="checkbox" id="reads"> reads <span id="readCount"></span></label>
	<label id="rawLabel" hidden title="Show what the dialect profile hides or draws inside other boxes"><input type="checkbox" id="raw"> all nodes <span id="dialect"></span></label>
	<button id="sideToggle" hidden title="Show or hide the side panel"></button>
	<span id="status"></span>
</header>
<div id="banner" hidden></div>
<div id="main">
<svg id="canvas" xmlns="http://www.w3.org/2000/svg"><defs>
	<marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse"><path d="M0,0 L10,5 L0,10 z"/></marker>
</defs><g id="world"></g></svg>
<aside id="side" hidden></aside>
</div>
<script nonce="${nonce}" src="${media('graph.js')}"></script>
</body>
</html>`;
	}
}
