// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Dialect profiles: how a dialect's graph should read. A dialect extension declares
//   "contributes": { "nodelangDialects": [{ "id": "animantis", "profile": "./animantis.profile.json" }] }
// and the viewer applies the profile whose id matches the file header (`#! nodelang 0.5 animantis`). Data only: no
// dialect code runs. Every field is optional; an unknown field is an error so a typo never silently does nothing.
import { flatten, GraphEdge, GraphModel, GraphNode, NodeStyle } from './model';

/** Theme chart colours (`--vscode-charts-<name>`), so profiles stay readable in every theme. */
export const profileColors = ['red', 'orange', 'yellow', 'green', 'blue', 'purple'] as const;
export type ProfileColor = (typeof profileColors)[number];

export interface TypeStyle extends NodeStyle {
	color?: ProfileColor;
}

export interface DialectProfile {
	/** Matches the header's dialect name. */
	id: string;
	/** Statement types (or anonymous section names) left out of the view; the toolbar can show them. Their wires into
	 *  kept nodes become rows there (`asset: Jump`). */
	hide: string[];
	/** Leaf node types drawn inside their one consumer (`state(JumpP)` shows the JumpP sequence in the state box) when the
	 *  node has no incoming edge and exactly one outgoing wire. */
	inline: string[];
	/** Blocks of these types (or section names) start folded; replaces the generic "6+ declarations" rule. */
	folded?: string[];
	/** Types drawn with the default look on purpose (no style). Data for the dialect's coverage test; the viewer ignores it. */
	generic: string[];
	types: Record<string, TypeStyle>;
}

const profileKeys = new Set(['id', 'hide', 'inline', 'folded', 'generic', 'types']);
const styleKeys = new Set(['color', 'shape', 'layout']);

/** Validates a parsed profile file; throws with the offending path. */
export function parseProfile(raw: unknown, where: string): DialectProfile {
	const fail = (message: string): never => {
		throw new Error(`${where}: ${message}`);
	};
	if (typeof raw !== 'object' || raw === null || Array.isArray(raw)) fail('a profile is a JSON object');
	const value = raw as Record<string, unknown>;
	for (const key of Object.keys(value)) if (!profileKeys.has(key)) fail(`unknown field "${key}"`);
	if (typeof value.id !== 'string' || value.id === '') fail('"id" must be the dialect name');
	const names = (key: string): string[] | undefined => {
		const list = value[key];
		if (list === undefined) return undefined;
		if (!Array.isArray(list) || !list.every((item) => typeof item === 'string')) fail(`"${key}" must be a list of type names`);
		return list as string[];
	};
	const types: Record<string, TypeStyle> = {};
	if (value.types !== undefined) {
		if (typeof value.types !== 'object' || value.types === null || Array.isArray(value.types)) fail('"types" must be an object');
		for (const [type, style] of Object.entries(value.types as Record<string, unknown>)) {
			if (typeof style !== 'object' || style === null) fail(`types.${type} must be an object`);
			const s = style as Record<string, unknown>;
			for (const key of Object.keys(s)) if (!styleKeys.has(key)) fail(`types.${type}: unknown field "${key}"`);
			if (s.color !== undefined && !profileColors.includes(s.color as ProfileColor)) fail(`types.${type}.color must be one of ${profileColors.join(', ')}`);
			if (s.shape !== undefined && s.shape !== 'state') fail(`types.${type}.shape must be "state"`);
			if (s.layout !== undefined && s.layout !== 'machine') fail(`types.${type}.layout must be "machine"`);
			types[type] = s as TypeStyle;
		}
	}
	return { id: value.id as string, hide: names('hide') ?? [], inline: names('inline') ?? [], folded: names('folded'), generic: names('generic') ?? [], types };
}

/** The type a profile matches a node by: its statement type, or the section name of an anonymous block. */
function typeOf(node: GraphNode): string {
	return node.type || node.label;
}

export interface ApplyOptions {
	/** Toolbar switch: draw the hidden types too. */
	showHidden: boolean;
}

/** Returns a new model with the profile applied; the input is not changed. */
export function applyProfile(model: GraphModel, profile: DialectProfile, options: ApplyOptions = { showHidden: false }): GraphModel {
	const clone = (node: GraphNode): GraphNode => ({ ...node, rows: [...node.rows], children: node.children.map(clone), extraLines: [...(node.extraLines ?? [])] });
	let nodes = model.nodes.map(clone);
	let edges: GraphEdge[] = model.edges.map((edge) => ({ ...edge }));
	const byId = () => new Map(flatten(nodes).map((node) => [node.id, node]));

	const remove = (gone: Set<string>): void => {
		const prune = (list: GraphNode[]): GraphNode[] => list.filter((node) => !gone.has(node.id)).map((node) => ({ ...node, children: prune(node.children) }));
		nodes = prune(nodes);
		edges = edges.filter((edge) => !gone.has(edge.source) && !gone.has(edge.target));
	};
	/** Every id at or under a removed node. */
	const subtree = (node: GraphNode): string[] => [node.id, ...node.children.flatMap(subtree)];
	const nameOf = (id: string) => id.slice(id.lastIndexOf('/') + 1);

	// 1. Hidden types: their wires into kept nodes become rows there.
	if (!options.showHidden && profile.hide.length > 0) {
		const hidden = new Set(profile.hide);
		const gone = new Set(flatten(nodes).filter((node) => hidden.has(typeOf(node))).flatMap(subtree));
		const nodesById = byId();
		for (const edge of edges) {
			if (edge.kind !== 'wire' || !gone.has(edge.source) || gone.has(edge.target)) continue;
			const target = nodesById.get(edge.target)!;
			target.rows.push(`${edge.label ? edge.label + ': ' : ''}${nameOf(edge.source)}`);
		}
		remove(gone);
	}

	// 2. Inline single-use leaves into their consumer.
	if (profile.inline.length > 0) {
		const inline = new Set(profile.inline);
		const nodesById = byId();
		const gone = new Set<string>();
		for (const node of flatten(nodes)) {
			if (!inline.has(node.type) || node.children.length > 0) continue;
			// Anything flowing in (a wire, a transition) keeps it a box of its own; a read into it is dropped with it.
			if (edges.some((edge) => edge.target === node.id && edge.kind !== 'read')) continue;
			const out = edges.filter((edge) => edge.source === node.id);
			if (out.length !== 1 || out[0].kind !== 'wire') continue;
			const host = nodesById.get(out[0].target);
			if (!host || gone.has(host.id)) continue;
			const key = out[0].label;
			host.rows.unshift(`${key ? key + ': ' : ''}▸ ${node.label}  ${node.type}`, ...node.rows.map((row) => `    ${row}`));
			host.extraLines = [...(host.extraLines ?? []), node.line];
			gone.add(node.id);
		}
		remove(gone);
	}

	// 3. Styles.
	for (const node of flatten(nodes)) {
		const style = profile.types[typeOf(node)];
		if (style) node.style = { ...style };
	}

	return { ...model, nodes, edges };
}

/** The profile's folded blocks, or undefined to keep the generic rule. */
export function profileFolded(model: GraphModel, profile: DialectProfile | undefined): string[] | undefined {
	if (!profile?.folded) return undefined;
	const folded = new Set(profile.folded);
	return flatten(model.nodes).filter((node) => node.children.length > 0 && folded.has(typeOf(node))).map((node) => node.id);
}
