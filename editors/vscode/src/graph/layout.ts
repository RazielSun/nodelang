// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Places the graph with elkjs (Eclipse Layout Kernel, EPL-2.0 OR GPL-3.0; see THIRD_PARTY_NOTICES.md): layered,
// left to right, orthogonal edges, blocks as nested containers. Runs in the extension host; the webview only draws.
import ELK from 'elkjs/lib/elk.bundled.js';
import type { ElkExtendedEdge, ElkNode } from 'elkjs/lib/elk-api';
import { EdgeKind, GraphModel, GraphNode, NodeStyle } from './model';

/** Box metrics shared with the webview's drawing (graph.css): a monospace-ish estimate, no DOM measuring. */
export const metrics = {
	charWidth: 7.2,
	titleHeight: 22,
	typeHeight: 16,
	rowHeight: 15,
	padX: 10,
	padY: 6,
	minWidth: 90,
	blockHeader: 28,
	blockPad: 14,
};

export interface PlacedNode {
	id: string;
	label: string;
	type: string;
	kind: GraphNode['kind'];
	line: number;
	rows: string[];
	x: number;
	y: number;
	width: number;
	height: number;
	/** Nesting depth (0 = top level), for container shading. */
	depth: number;
	container: boolean;
	/** A block that has children; folded = drawn as one box listing their names. */
	foldable: boolean;
	folded: boolean;
	style?: NodeStyle;
}

export interface PlacedEdge {
	id: string;
	kind: EdgeKind;
	label: string;
	detail: string;
	line: number;
	source: string;
	target: string;
	/** Absolute coordinates: a polyline, or for `curve` a start point followed by cubic Bézier triples (ELK splines). */
	points: { x: number; y: number }[];
	curve: boolean;
	labelAt?: { x: number; y: number };
	/** The label as drawn: clipped to the space reserved for it, so it never runs into a neighbour. */
	labelText?: string;
	labelSize?: { width: number; height: number };
}

export interface PlacedGraph {
	title: string;
	width: number;
	height: number;
	nodes: PlacedNode[];
	edges: PlacedEdge[];
	errors: GraphModel['errors'];
}

export interface LayoutOptions {
	/** Draw `read` edges (expression reads); off by default, they crowd large graphs. */
	reads: boolean;
	/** Block ids drawn folded: one box, their children's names as rows, edges attached to the box. */
	folded?: ReadonlySet<string>;
	/** The user's moves (personal, never in the source): node id -> offset from its automatic place. A moved block
	 *  carries its children. Edges whose ends moved apart are redrawn straight between the boxes. */
	offsets?: Readonly<Record<string, { dx: number; dy: number }>>;
}

/** The rows a folded block shows: its own rows, then one line per child (`name  type`). */
function foldedRows(node: GraphNode): string[] {
	const width = Math.min(24, Math.max(...node.children.map((child) => child.label.length)));
	return [...node.rows, ...node.children.map((child) => (child.type ? `${child.label.padEnd(width)}  ${child.type}` : child.label))];
}

function boxSize(node: GraphNode): { width: number; height: number } {
	const longest = Math.max(node.label.length + 1, node.type.length, ...node.rows.map((row) => row.length));
	const width = Math.max(metrics.minWidth, Math.ceil(longest * metrics.charWidth) + metrics.padX * 2);
	const height = metrics.titleHeight + (node.type ? metrics.typeHeight : 0) + node.rows.length * metrics.rowHeight + metrics.padY;
	return { width, height };
}

/** The deepest container holding both ends: ELK wants a cross-hierarchy edge declared there. */
function commonParent(a: string, b: string, parents: Map<string, string | undefined>): string | undefined {
	const chain = new Set<string | undefined>();
	for (let id: string | undefined = parents.get(a); ; id = parents.get(id!)) {
		chain.add(id);
		if (id === undefined) break;
	}
	for (let id: string | undefined = parents.get(b); ; id = parents.get(id!)) {
		if (chain.has(id)) return id;
		if (id === undefined) return undefined;
	}
}

/** A state machine is laid out on its own (SEPARATE_CHILDREN): states flow top to bottom with spline transitions, so
 *  back and forth transitions read as two curves instead of long orthogonal detours. */
const machineOptions: Record<string, string> = {
	'elk.hierarchyHandling': 'SEPARATE_CHILDREN',
	'elk.algorithm': 'layered',
	'elk.direction': 'DOWN',
	'elk.edgeRouting': 'SPLINES',
	'elk.layered.spacing.nodeNodeBetweenLayers': '60',
	'elk.spacing.nodeNode': '40',
	'elk.spacing.edgeLabel': '4',
	'elk.edgeLabels.inline': 'true',
};

/** Edge labels: 10 px monospace. 6.6 px per character is the widest of the editor fonts we measured (the in-VS Code
 *  suite checks drawn labels for overlaps), plus a little padding for the label's background. */
const labelChars = 30;
const labelCharWidth = 6.6;

export function labelText(label: string): string {
	return label.length > labelChars ? label.slice(0, labelChars - 1) + '…' : label;
}

export function labelSize(text: string): { width: number; height: number } {
	return { width: text.length * labelCharWidth + 6, height: 15 };
}

function flattenIds(node: GraphNode): string[] {
	return node.children.flatMap((child) => [child.id, ...flattenIds(child)]);
}

export async function layoutGraph(model: GraphModel, options: LayoutOptions = { reads: false }): Promise<PlacedGraph> {
	const folded = options.folded ?? new Set<string>();
	/** Hidden node id -> the folded block that stands for it. */
	const visible = new Map<string, string>();
	const parents = new Map<string, string | undefined>();
	const byId = new Map<string, ElkNode>();
	const info = new Map<string, { node: GraphNode; depth: number }>();

	const toElk = (node: GraphNode, parent: string | undefined, depth: number): ElkNode => {
		parents.set(node.id, parent);
		info.set(node.id, { node, depth });
		const elk: ElkNode = { id: node.id };
		if (node.children.length > 0 && folded.has(node.id)) {
			for (const child of flattenIds(node)) visible.set(child, node.id);
			Object.assign(elk, boxSize({ ...node, rows: foldedRows(node), children: [] }));
		} else if (node.children.length > 0) {
			elk.layoutOptions = {
				...(node.style?.layout === 'machine' ? machineOptions : {}),
				'elk.padding': `[top=${metrics.blockHeader + (node.rows.length * metrics.rowHeight)},left=${metrics.blockPad},bottom=${metrics.blockPad},right=${metrics.blockPad}]`,
			};
			elk.children = node.children.map((child) => toElk(child, node.id, depth + 1));
			elk.edges = [];
		} else {
			Object.assign(elk, boxSize(node));
		}
		byId.set(node.id, elk);
		return elk;
	};

	const root: ElkNode = {
		id: '__root',
		layoutOptions: {
			'elk.algorithm': 'layered',
			'elk.direction': 'RIGHT',
			'elk.hierarchyHandling': 'INCLUDE_CHILDREN',
			'elk.edgeRouting': 'ORTHOGONAL',
			'elk.layered.spacing.nodeNodeBetweenLayers': '40',
			'elk.spacing.nodeNode': '18',
			'elk.spacing.edgeNode': '12',
			'elk.layered.nodePlacement.strategy': 'BRANDES_KOEPF',
			'elk.layered.considerModelOrder.strategy': 'NODES_AND_EDGES',
			'elk.json.shapeCoords': 'ROOT',
			'elk.json.edgeCoords': 'ROOT',
		},
		children: model.nodes.map((node) => toElk(node, undefined, 0)),
		edges: [],
	};

	// An edge into or out of a folded block attaches to the block; its label names the hidden end.
	const shown = (id: string) => visible.get(id) ?? id;
	// A machine is laid out on its own; an edge crossing its frame attaches to the frame and names the state.
	const machines = [...info.values()].filter(({ node }) => node.style?.layout === 'machine' && node.children.length > 0 && !folded.has(node.id)).map(({ node }) => node.id);
	const machineOf = (id: string) => machines.filter((m) => id.startsWith(m + '/')).sort((a, b) => b.length - a.length)[0];
	const nameOf = (id: string) => id.slice(id.lastIndexOf('/') + 1);
	const kept = model.edges
		.filter((edge) => options.reads || edge.kind !== 'read')
		.map((edge) => {
			let source = shown(edge.source);
			let target = shown(edge.target);
			const ms = machineOf(source);
			const mt = machineOf(target);
			if (ms && !target.startsWith(ms + '/')) source = ms;
			if (mt && !source.startsWith(mt + '/') && source !== mt) target = mt;
			const parts = [source !== edge.source ? nameOf(edge.source) : '', edge.label, target !== edge.target ? `→ ${nameOf(edge.target)}` : ''].filter(Boolean);
			return { ...edge, source, target, label: parts.join(' ') };
		})
		.filter((edge) => edge.source !== edge.target && byId.has(edge.source) && byId.has(edge.target));
	for (const edge of kept) {
		const elkEdge: ElkExtendedEdge = { id: edge.id, sources: [edge.source], targets: [edge.target] };
		if (edge.label) {
			const text = labelText(edge.label);
			elkEdge.labels = [{ text, ...labelSize(text) }];
		}
		const owner = commonParent(edge.source, edge.target, parents);
		(owner ? byId.get(owner)!.edges! : root.edges!).push(elkEdge);
	}

	const placed = await new ELK().layout(root);

	const nodes: PlacedNode[] = [];
	const collect = (elk: ElkNode): void => {
		for (const child of elk.children ?? []) {
			const { node, depth } = info.get(child.id)!;
			const isFolded = folded.has(node.id) && node.children.length > 0;
			nodes.push({
				id: node.id,
				label: node.label,
				type: node.type,
				kind: node.kind,
				line: node.line,
				rows: isFolded ? foldedRows(node) : node.rows,
				x: child.x ?? 0,
				y: child.y ?? 0,
				width: child.width ?? 0,
				height: child.height ?? 0,
				depth,
				container: node.children.length > 0 && !isFolded,
				foldable: node.children.length > 0,
				folded: isFolded,
				style: node.style,
			});
			collect(child);
		}
	};
	collect(placed);

	const edges: PlacedEdge[] = [];
	const source = new Map(kept.map((edge) => [edge.id, edge]));
	const collectEdges = (elk: ElkNode): void => {
		const curved = info.get(elk.id)?.node.style?.layout === 'machine';
		for (const edge of (elk.edges ?? []) as ElkExtendedEdge[]) {
			const original = source.get(edge.id)!;
			const points = (edge.sections ?? []).flatMap((section) => [section.startPoint, ...(section.bendPoints ?? []), section.endPoint]);
			const label = edge.labels?.[0];
			edges.push({
				id: original.id,
				kind: original.kind,
				label: original.label,
				detail: original.detail,
				line: original.line,
				source: original.source,
				target: original.target,
				points,
				curve: curved && points.length > 1 && (points.length - 1) % 3 === 0,
				labelAt: label && label.x !== undefined && label.y !== undefined ? { x: label.x, y: label.y } : undefined,
				labelText: label?.text,
				labelSize: label ? { width: label.width ?? 0, height: label.height ?? 0 } : undefined,
			});
		}
		for (const child of elk.children ?? []) collectEdges(child);
	};
	collectEdges(placed);

	return applyOffsets({ title: model.title, width: placed.width ?? 0, height: placed.height ?? 0, nodes, edges, errors: model.errors }, options.offsets ?? {});
}

/** Shifts moved nodes (and what they contain) and re-routes the edges their move broke; grows the canvas to fit. */
export function applyOffsets(graph: PlacedGraph, offsets: Readonly<Record<string, { dx: number; dy: number }>>): PlacedGraph {
	if (Object.keys(offsets).length === 0) return graph;
	const total = (id: string) => {
		let dx = 0, dy = 0;
		for (let at = id; at; at = at.includes('/') ? at.slice(0, at.lastIndexOf('/')) : '') {
			const o = offsets[at];
			if (o) { dx += o.dx; dy += o.dy; }
		}
		return { dx, dy };
	};
	const nodes = graph.nodes.map((node) => {
		const { dx, dy } = total(node.id);
		return dx || dy ? { ...node, x: node.x + dx, y: node.y + dy } : node;
	});
	const byId = new Map(nodes.map((node) => [node.id, node]));
	const edges = graph.edges.map((edge) => {
		const a = total(edge.source), b = total(edge.target);
		if (a.dx === b.dx && a.dy === b.dy) {
			// Both ends moved together (or not at all): the route moves with them.
			if (!a.dx && !a.dy) return edge;
			return { ...edge, points: edge.points.map((p) => ({ x: p.x + a.dx, y: p.y + a.dy })), labelAt: edge.labelAt && { x: edge.labelAt.x + a.dx, y: edge.labelAt.y + a.dy } };
		}
		const from = byId.get(edge.source), to = byId.get(edge.target);
		if (!from || !to) return edge;
		const start = border(from, to), end = border(to, from);
		const size = edge.labelSize ?? { width: 0, height: 0 };
		return { ...edge, curve: false, points: [start, end], labelAt: edge.labelAt && { x: (start.x + end.x) / 2 - size.width / 2, y: (start.y + end.y) / 2 - size.height / 2 } };
	});
	const width = Math.max(graph.width, ...nodes.map((n) => n.x + n.width + 12));
	const height = Math.max(graph.height, ...nodes.map((n) => n.y + n.height + 12));
	return { ...graph, nodes, edges, width, height };
}

/** Where the line from a's centre to b's centre leaves a's box. */
function border(a: PlacedNode, b: PlacedNode): { x: number; y: number } {
	const cx = a.x + a.width / 2, cy = a.y + a.height / 2;
	const dx = b.x + b.width / 2 - cx, dy = b.y + b.height / 2 - cy;
	if (!dx && !dy) return { x: cx, y: cy };
	const scale = Math.min(Math.abs(a.width / 2 / (dx || 1e-9)), Math.abs(a.height / 2 / (dy || 1e-9)));
	return { x: cx + dx * scale, y: cy + dy * scale };
}
