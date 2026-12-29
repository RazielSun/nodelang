// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// The API this extension's activate() returns. A dialect extension lists "razielsun.nodelang-vscode" in
// extensionDependencies and reads it with vscode.extensions.getExtension('razielsun.nodelang-vscode')!.exports.
// Bump apiVersion on any breaking change; consumers check it.
import { Checker } from './checkers';
import { GraphDump } from './graph/dump';
import { GraphBuild, GraphProvider, GraphProviderInput, SidePanel, SidePanelSection } from './graph/provider';
import { ExecResult, ToolRun } from './tools';

export interface NodeLangApi {
	apiVersion: 1;
	/** Routes matching files' checks to this checker; Problems, status bar and scheduling stay here. Returns unregister. */
	registerChecker(checker: Checker): () => void;
	/** Runs a native tool the way checks do (.ps1 via PowerShell, .cmd via cmd.exe, a missing script = 'missing'). */
	runTool(run: ToolRun, cwd: string): Promise<ExecResult>;
	/** Added in extension 0.4 (same apiVersion: additive). The provider builds the graph for matching files. */
	registerGraphProvider?(provider: GraphProvider): () => void;
	/** Added in extension 0.5 (additive): the library's analysis of the document's current text (ids, references, spans). */
	analysis?(document: import('vscode').TextDocument): Promise<GraphDump | undefined>;
}

export type { CheckResult } from './tools';
export type { Checker, ExecResult, GraphBuild, GraphProvider, GraphProviderInput, SidePanel, SidePanelSection, ToolRun };
