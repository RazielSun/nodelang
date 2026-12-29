// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Turns `nodelang graph --json` into the drawn graph: boxes for nodes, containers for blocks, edges for references.
// Scopes and name resolution are the library's (nodelang.hpp `analyze`, GRAMMAR.md); this file only decides what is
// a row, what is an edge and how nodes nest. A dialect profile (profile.ts) or provider refines the picture.
import { Dump, DumpStatement, DumpValue, GraphDump, GraphDumpRef } from './dump';

export type NodeKind = 'node' | 'block' | 'param' | 'input' | 'output' | 'any';
export type EdgeKind = 'wire' | 'read' | 'edge';

export interface GraphNode {
	id: string;
	/** Bold title: the node name, or the block type for an anonymous block. */
	label: string;
	/** Under the title: the node type (empty for anonymous blocks). */
	type: string;
	kind: NodeKind;
	/** 1-based source line; 0 when unknown. */
	line: number;
	/** Last line the node's text covers (its block's last child), for cursor -> node. */
	endLine: number;
	/** Scalar args shown in the box, `key: value` (positional: value). */
	rows: string[];
	children: GraphNode[];
	/** Lines of nodes drawn inside this one (a dialect profile's inline), for cursor -> highlight. */
	extraLines?: number[];
	/** Set by a dialect profile. */
	style?: NodeStyle;
}

export interface NodeStyle {
	/** A theme chart colour name (`--vscode-charts-<color>`): box border and type text. */
	color?: string;
	/** `state`: rounded pill (state machine states). */
	shape?: 'state';
	/** A block laid out as a state machine: its own compact layout; edges from outside land on the block. */
	layout?: 'machine';
}

export interface GraphEdge {
	id: string;
	source: string;
	target: string;
	kind: EdgeKind;
	/** Short text on the edge: the arg key for a wire, the condition (`when`) for a transition. */
	label: string;
	/** Full text for the tooltip: every arg of an edge statement. Empty when it adds nothing to the label. */
	detail: string;
	line: number;
}

export interface GraphModel {
	title: string;
	/** The header's dialect (`#! nodelang 0.5 animantis`), empty for plain NodeLang. */
	dialect: string;
	nodes: GraphNode[];
	edges: GraphEdge[];
	errors: { line: number; message: string }[];
}

const maxRowText = 42;

const maxLabelText = 32;

function clipLabel(text: string): string {
	const flat = text.replace(/\s+/g, ' ').trim();
	return flat.length > maxLabelText ? flat.slice(0, maxLabelText - 1) + '…' : flat;
}

function clip(text: string): string {
	const flat = text.replace(/\s+/g, ' ').trim();
	return flat.length > maxRowText ? flat.slice(0, maxRowText - 1) + '…' : flat;
}

/** The statement a dump path points at. */
function statementAt(dump: Dump, path: readonly number[]): DumpStatement | undefined {
	let list = dump.statements;
	let statement: DumpStatement | undefined;
	for (const index of path) {
		statement = list[index];
		if (!statement) return undefined;
		list = statement.children;
	}
	return statement;
}

const samePath = (a: readonly number[], b: readonly number[]) => a.length === b.length && a.every((v, i) => v === b[i]);

/** Builds the drawn graph from `nodelang graph --json`. Ids, scopes and references come from the library
 *  (nodelang.hpp `analyze`); this keeps only presentation: rows, labels, nesting, one edge per pair and key. */
export function buildGraph(graph: GraphDump, title: string): GraphModel {
	const dump = graph.dump;
	const byId = new Map<string, GraphNode>();
	const roots: GraphNode[] = [];
	const edges: GraphEdge[] = [];
	const addEdge = (source: string, target: string, kind: EdgeKind, label: string, line: number, detail = ''): void => {
		if (source === target) return;
		// One wire per pair and key; a read never duplicates a wire or another read.
		if (edges.some((e) => e.source === source && e.target === target && (e.label === label || (kind === 'read' && e.kind !== 'edge')))) return;
		edges.push({ id: `e${edges.length}`, source, target, kind, label, detail, line });
	};

	for (const entry of graph.nodes) {
		const statement = entry.path.length > 0 ? statementAt(dump, entry.path) : undefined;
		const label = entry.kind === 'any' ? 'any' : statement ? statement.name || statement.type : entry.id.slice(entry.id.indexOf(':') + 1);
		const type = statement ? (statement.name ? statement.type : '') : entry.kind === 'any' ? '' : entry.kind;
		const node: GraphNode = { id: entry.id, label, type, kind: entry.kind, line: entry.span.line, endLine: entry.endLine, rows: [], children: [] };
		byId.set(entry.id, node);
		const slash = entry.id.lastIndexOf('/');
		const parent = slash > 0 ? byId.get(entry.id.slice(0, slash)) : undefined;
		if (parent && entry.kind === 'any') parent.children.unshift(node);
		else if (parent) parent.children.push(node);
		else roots.push(node);
	}

	// Rows: the args that did not become wires (an Ident or a list of them that the library resolved).
	const wiredBy = (path: readonly number[]) => graph.refs.filter((r) => r.kind === 'wire' && samePath(r.statement, path));
	const isWired = (value: DumpValue, key: string, wires: GraphDumpRef[]): boolean => {
		if (value.kind === 'ident') return wires.some((w) => w.name === value.text && (w.key === key || w.key.startsWith(key + '.')));
		if (value.items) return value.items.some((item, i) => isWired(item, value.keys?.[i] ? (key ? `${key}.${value.keys[i]}` : value.keys[i]) : key, wires));
		return false;
	};
	for (const entry of graph.nodes) {
		const statement = entry.path.length > 0 ? statementAt(dump, entry.path) : undefined;
		if (!statement) continue;
		const node = byId.get(entry.id)!;
		const wires = wiredBy(entry.path);
		node.rows = statement.args.filter((arg) => !isWired(arg.value, arg.key, wires)).map((arg) => clip(arg.key ? `${arg.key}: ${arg.value.text}` : arg.value.text));
		if (statement.body !== null) node.rows.push(clip('body: ' + statement.body));
	}

	for (const ref of graph.refs) {
		const line = ref.span.line;
		if (ref.kind === 'edge') {
			const statement = statementAt(dump, ref.statement);
			const args = statement?.args ?? [];
			// The condition is what tells transitions apart; blend times and the rest go to the tooltip.
			const detail = args.map((arg) => (arg.key ? `${arg.key}: ${arg.value.text}` : arg.value.text)).join(', ');
			const condition = args.find((arg) => arg.key === 'when') ?? args[0];
			const label = condition ? clipLabel(condition.value.text) : '';
			addEdge(ref.source, ref.target, 'edge', label, line, detail === label ? '' : detail);
		} else if (ref.kind === 'wire' && isNested(ref.source, ref.target)) {
			// A block naming its own child (`graph(output: Main) { Main = … }`) is not drawable as an edge; the arg stays a row.
			byId.get(ref.target)?.rows.push(clip(`${ref.key ? ref.key + ': ' : ''}${ref.name}`));
		} else if (ref.kind === 'read' && isNested(ref.source, ref.target)) {
			continue;
		} else {
			addEdge(ref.source, ref.target, ref.kind, ref.kind === 'wire' ? ref.key : '', line);
		}
	}

	return {
		title,
		dialect: dump.header?.dialect ?? '',
		nodes: roots,
		edges,
		errors: (dump.diags ?? []).filter((diag) => diag.error !== false && diag.severity !== 'warning').map((diag) => ({ line: diag.line, message: diag.message })),
	};
}

function isNested(a: string, b: string): boolean {
	return a.startsWith(b + '/') || b.startsWith(a + '/');
}

export function flatten(nodes: readonly GraphNode[]): GraphNode[] {
	return nodes.flatMap((node) => [node, ...flatten(node.children)]);
}

export function findNode(nodes: readonly GraphNode[], id: string): GraphNode | undefined {
	for (const node of nodes) {
		if (node.id === id) return node;
		const inner = findNode(node.children, id);
		if (inner) return inner;
	}
	return undefined;
}

/** The innermost node whose lines contain `line` (1-based), for cursor -> highlight. */
export function nodeAtLine(model: GraphModel, line: number): GraphNode | undefined {
	let best: GraphNode | undefined;
	for (const node of flatten(model.nodes)) {
		if (node.extraLines?.includes(line)) return node;
		if (node.line === 0 || line < node.line || line > Math.max(node.line, node.endLine)) continue;
		if (!best || node.line >= best.line) best = node;
	}
	return best;
}

/** A list of declarations (`inputs { }`, `resources { }`) this long starts folded: it is a table, not a flow. */
export const foldListAt = 6;

/** Top-level blocks whose children are all plain nodes and at least foldListAt of them. */
export function defaultFolded(model: GraphModel): string[] {
	return model.nodes
		.filter((node) => node.children.length >= foldListAt && node.children.every((child) => child.children.length === 0))
		.map((node) => node.id);
}
