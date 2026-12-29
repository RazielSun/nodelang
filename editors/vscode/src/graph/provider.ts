// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// A dialect that knows more than the NodeLang text (DirectorLab: the compiled step program from `dirlab dump`) builds
// the graph itself. It returns the same GraphModel the generic view draws; layout, drawing, folding, click to line and
// highlight stay here.
import { Dump } from './dump';
import { GraphModel } from './model';

export interface GraphProviderInput {
	fileName: string;
	/** The workspace folder (tool paths are relative to it). */
	folder: string;
	/** NodeLang's own dump of the saved file (headers, args), already parsed. */
	dump: Dump;
}

/** A side panel beside the graph (DirectorLab: the paths through each node). Every item can jump to a line. */
export interface SidePanel {
	/** Toolbar button text. */
	title: string;
	sections: SidePanelSection[];
}

export interface SidePanelSection {
	title: string;
	line: number;
	/** The graph node this section belongs to: the cursor on that node scrolls the panel here. */
	node?: string;
	/** Short note after the title (`2 paths`, `limit hit`). */
	note?: string;
	items: { text: string; line: number; kind?: 'item' | 'warning' | 'detail' }[];
}

export type GraphBuild =
	| { status: 'ok'; model: GraphModel; folded?: string[]; panel?: SidePanel }
	| { status: 'failed'; message: string; errors?: { line: number; message: string }[] };

export interface GraphProvider {
	/** Shown in the toolbar. */
	id: string;
	matches(fileName: string): boolean;
	/** 'save': the provider reads the file from disk (a slow tool); the graph follows saves, not keystrokes. */
	refresh: 'edit' | 'save';
	build(input: GraphProviderInput): Promise<GraphBuild>;
}
