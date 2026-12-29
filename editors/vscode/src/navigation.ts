// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Navigation on the library's analysis (nodelang graph --json): outline, go to definition, find references. Pure
// functions over a GraphDump and the document's lines, so they are tested without VS Code; extension.ts adapts them.
import { byteColumnToIndex } from './diagnostics';
import { GraphDump, GraphDumpNode, GraphSpan } from './graph/dump';

/** 0-based line, UTF-16 start/end: what VS Code ranges use. */
export interface TextRange {
	line: number;
	start: number;
	end: number;
}

export function toTextRange(span: GraphSpan, lines: readonly string[]): TextRange {
	const line = Math.max(0, span.line - 1);
	const text = lines[line] ?? '';
	return { line, start: byteColumnToIndex(text, span.column), end: byteColumnToIndex(text, span.column + span.length) };
}

const inside = (range: TextRange, line: number, character: number) => range.line === line && character >= range.start && character <= range.end;

export interface OutlineSymbol {
	name: string;
	detail: string;
	kind: GraphDumpNode['kind'];
	/** The whole statement (lines), for the outline's extent. */
	range: { startLine: number; endLine: number };
	selection: TextRange;
	children: OutlineSymbol[];
}

/** Statement nodes, nested by block, plus declarations; the any-source boxes are not symbols. */
export function outline(graph: GraphDump, lines: readonly string[]): OutlineSymbol[] {
	const roots: OutlineSymbol[] = [];
	const byId = new Map<string, OutlineSymbol>();
	for (const node of graph.nodes) {
		if (node.kind === 'any') continue;
		const statement = statementAt(graph, node.path);
		const name = statement ? statement.name || statement.type : node.id.slice(node.id.indexOf(':') + 1);
		const detail = statement ? (statement.name ? statement.type : '') : node.kind;
		const symbol: OutlineSymbol = {
			name,
			detail,
			kind: node.kind,
			range: { startLine: node.span.line - 1, endLine: Math.max(node.span.line, node.endLine) - 1 },
			selection: toTextRange(node.name, lines),
			children: [],
		};
		byId.set(node.id, symbol);
		const slash = node.id.lastIndexOf('/');
		const parent = slash > 0 ? byId.get(node.id.slice(0, slash)) : undefined;
		(parent ? parent.children : roots).push(symbol);
	}
	return roots;
}

function statementAt(graph: GraphDump, path: readonly number[]) {
	let list = graph.dump.statements;
	let statement = undefined as (typeof list)[number] | undefined;
	for (const index of path) {
		statement = list[index];
		if (!statement) return undefined;
		list = statement.children;
	}
	return path.length > 0 ? statement : undefined;
}

/** The node the cursor names: a reference to it (wire, edge end, read) or its own name. */
export function nodeAt(graph: GraphDump, lines: readonly string[], line: number, character: number): GraphDumpNode | undefined {
	for (const ref of graph.refs) {
		// An edge's span names its target; its fromSpan names its source.
		const named = ref.kind === 'edge' ? ref.target : ref.source;
		if (inside(toTextRange(ref.span, lines), line, character)) return graph.nodes.find((node) => node.id === named);
		if (ref.fromSpan && inside(toTextRange(ref.fromSpan, lines), line, character)) return graph.nodes.find((node) => node.id === ref.source);
	}
	return graph.nodes.find((node) => node.kind !== 'any' && node.path.length > 0 && inside(toTextRange(node.name, lines), line, character));
}

/** Where a node is declared: its name. */
export function definitionOf(node: GraphDumpNode, lines: readonly string[]): TextRange {
	return toTextRange(node.name, lines);
}

/** Every place that names the node (wires, edge ends, reads), optionally with the declaration first. */
export function referencesTo(graph: GraphDump, lines: readonly string[], nodeId: string, includeDeclaration: boolean): TextRange[] {
	const out: TextRange[] = [];
	const node = graph.nodes.find((n) => n.id === nodeId);
	if (includeDeclaration && node) out.push(definitionOf(node, lines));
	for (const ref of graph.refs) {
		if (ref.kind !== 'edge' && ref.source === nodeId) out.push(toTextRange(ref.span, lines));
		if (ref.kind === 'edge' && ref.target === nodeId) out.push(toTextRange(ref.span, lines));
		if (ref.kind === 'edge' && ref.source === nodeId && ref.fromSpan) out.push(toTextRange(ref.fromSpan, lines));
	}
	return out;
}
