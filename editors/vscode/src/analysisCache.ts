// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// One analysis per document version, shared by the graph view and the navigation providers: a request for a version
// already asked for reuses its promise, so the CLI runs once per edit whoever asks.
import * as vscode from 'vscode';
import { GraphDump } from './graph/dump';
import { graphText } from './graph/source';

export class AnalysisCache {
	private readonly entries = new Map<string, { version: number; text: string; result: ReturnType<typeof graphText> }>();

	constructor(private readonly cliFor: (document: vscode.TextDocument) => string, private readonly folderFor: (document: vscode.TextDocument) => string) {}

	/** The analysis of this exact text (the editor's, or a saved file's when a provider reads from disk). */
	analyzeText(document: vscode.TextDocument, text: string): ReturnType<typeof graphText> {
		const key = document.uri.toString();
		const cached = this.entries.get(key);
		if (cached && cached.text === text) return cached.result;
		const result = graphText(text, this.cliFor(document), this.folderFor(document));
		this.entries.set(key, { version: document.version, text, result });
		return result;
	}

	analyze(document: vscode.TextDocument): ReturnType<typeof graphText> {
		const cached = this.entries.get(document.uri.toString());
		if (cached && cached.version === document.version && cached.text === document.getText()) return cached.result;
		return this.analyzeText(document, document.getText());
	}

	/** The analysis, or undefined when the CLI is missing or broken (callers show nothing rather than guess). */
	async graph(document: vscode.TextDocument): Promise<GraphDump | undefined> {
		const fetched = await this.analyze(document);
		return fetched.status === 'ok' ? fetched.graph : undefined;
	}

	forget(document: vscode.TextDocument): void {
		this.entries.delete(document.uri.toString());
	}
}
