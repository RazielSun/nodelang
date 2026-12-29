// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Bounded source edits started from the graph. Each one is computed against the exact text the graph was
// built from and refused when anything is unclear; the caller applies it only if the document is still that version.
// Pure functions over a GraphDump, tested without VS Code.
import { GraphDump } from './dump';

export type EditResult = { ok: true; line: number; text: string } | { ok: false; reason: string };

const identifier = /^[A-Za-z_][A-Za-z0-9_]*(?:-[A-Za-z0-9_]+)*$/;

/** `from -> to` inserted as the last statement of the block both live in (just above its closing line). */
export function addTransition(graph: GraphDump, lines: readonly string[], fromId: string, toId: string): EditResult {
	const from = graph.nodes.find((n) => n.id === fromId);
	const to = graph.nodes.find((n) => n.id === toId);
	if (!from || !to) return { ok: false, reason: 'unknown node' };
	if (from.kind !== 'node' && from.kind !== 'block' || to.kind !== 'node' && to.kind !== 'block') return { ok: false, reason: 'only named statements can be connected' };
	const parentOf = (id: string) => (id.includes('/') ? id.slice(0, id.lastIndexOf('/')) : '');
	const parentId = parentOf(fromId);
	if (!parentId || parentId !== parentOf(toId)) return { ok: false, reason: 'a transition joins two nodes of the same block' };
	const parent = graph.nodes.find((n) => n.id === parentId);
	if (!parent || parent.endLine <= parent.span.line) return { ok: false, reason: 'the block has no closing line' };
	const fromName = fromId.slice(fromId.lastIndexOf('/') + 1);
	const toName = toId.slice(toId.lastIndexOf('/') + 1);
	if (!identifier.test(fromName) || !identifier.test(toName)) return { ok: false, reason: 'unnamed node' };
	if (graph.refs.some((r) => r.kind === 'edge' && r.source === fromId && r.target === toId)) return { ok: false, reason: `${fromName} -> ${toName} exists` };
	const closing = parent.endLine - 1; // 0-based line of `}`
	if (!/^\s*}/.test(lines[closing] ?? '')) return { ok: false, reason: 'the block does not end on its own line' };
	// The children's indentation (the first child's line), else the closing brace's plus two spaces.
	const firstChild = graph.nodes.find((n) => parentOf(n.id) === parentId && n.path.length > 0);
	const indent = firstChild ? /^\s*/.exec(lines[firstChild.span.line - 1] ?? '')![0] : /^\s*/.exec(lines[closing])![0] + '  ';
	return { ok: true, line: closing, text: `${indent}${fromName} -> ${toName}\n` };
}

export interface RenameRange {
	line: number; // 1-based, from the analysis
	column: number; // byte column
	length: number;
}

/** Every place to rewrite for a rename: the declaration's name and each reference that spells the name as is
 *  (`input.X` and other dotted forms are refused rather than half-renamed). */
export function renameRanges(graph: GraphDump, nodeId: string, newName: string): { ok: true; ranges: RenameRange[] } | { ok: false; reason: string } {
	if (!identifier.test(newName)) return { ok: false, reason: `'${newName}' is not a NodeLang name` };
	const node = graph.nodes.find((n) => n.id === nodeId);
	if (!node || node.path.length === 0) return { ok: false, reason: 'only statements can be renamed here' };
	const oldName = nodeId.slice(nodeId.lastIndexOf('/') + 1).replace(/#\d+$/, '');
	const parent = nodeId.includes('/') ? nodeId.slice(0, nodeId.lastIndexOf('/') + 1) : '';
	if (graph.nodes.some((n) => n.id === parent + newName)) return { ok: false, reason: `'${newName}' already exists in this scope` };
	const ranges: RenameRange[] = [{ line: node.name.line, column: node.name.column, length: node.name.length }];
	for (const ref of graph.refs) {
		const spans = [
			ref.kind !== 'edge' && ref.source === nodeId ? ref.span : undefined,
			ref.kind === 'edge' && ref.target === nodeId ? ref.span : undefined,
			ref.kind === 'edge' && ref.source === nodeId ? ref.fromSpan : undefined,
		];
		for (const span of spans) {
			if (!span) continue;
			if (span.length !== oldName.length) return { ok: false, reason: `a reference spells it differently (line ${span.line}); rename by hand` };
			ranges.push({ line: span.line, column: span.column, length: span.length });
		}
	}
	return { ok: true, ranges };
}
