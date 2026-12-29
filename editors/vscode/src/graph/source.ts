// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Gets the graph for the editor's current text: `nodelang graph --json -` with the text on stdin, so the graph follows
// unsaved edits. Exit 0 = clean, 1 = the result still comes, with diagnostics (a half-typed line); anything else is a
// broken tool. The shape is checked (readGraphDump) before anything uses it.
import { Exec, nodeExec, nodeLangGraph } from '../tools';
import { GraphDump, readGraphDump } from './dump';

export type GraphFetch = { status: 'ok'; graph: GraphDump } | { status: 'missing' | 'failed'; message: string };

export async function graphText(text: string, cli: string, cwd: string, exec: Exec = nodeExec): Promise<GraphFetch> {
	const result = await exec(nodeLangGraph(text, cli), cwd);
	if (result.code === 'missing') return { status: 'missing', message: `nodelang CLI not found: ${cli}` };
	if (result.code !== 0 && result.code !== 1) return { status: 'failed', message: `nodelang failed (exit ${result.code}): ${result.stderr.trim()}` };
	try {
		return { status: 'ok', graph: readGraphDump(result.stdout) };
	} catch (error) {
		return { status: 'failed', message: error instanceof Error ? error.message : String(error) };
	}
}
