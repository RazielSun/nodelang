// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// The JSON the nodelang CLI prints for `nodelang <file.ng>` (the corpus goldens' shape). Only what the graph reads.

export interface DumpValue {
	kind: 'ident' | 'number' | 'string' | 'bool' | 'expr' | 'path' | 'tuple' | 'list' | 'map' | string;
	text: string;
	items?: DumpValue[];
	keys?: string[];
}

export interface DumpArg {
	key: string;
	value: DumpValue;
}

export interface DumpStatement {
	/** node: `name = type(...)`; anon: `type(...)` / `type { }`; edge: `name -> to (...)`. */
	kind: 'node' | 'anon' | 'edge' | string;
	name: string;
	type: string;
	to: string;
	line: number;
	args: DumpArg[];
	body: string | null;
	children: DumpStatement[];
}

export interface DumpDecl {
	name: string;
	line?: number;
}

export interface DumpDiag {
	line: number;
	message: string;
	severity?: string;
	error?: boolean;
}

export interface Dump {
	header?: { major: number; minor: number; dialect: string };
	statements: DumpStatement[];
	outputs: { source: string; pin: string }[];
	params: DumpDecl[];
	inputs: DumpDecl[];
	outputPins: DumpDecl[];
	diags: DumpDiag[];
}

/** `nodelang graph --json`: the dump plus what the library resolved (nodelang.hpp `analyze`). Spans in UTF-8 bytes. */
export interface GraphSpan {
	line: number;
	column: number;
	length: number;
}

export interface GraphDumpNode {
	id: string;
	kind: 'node' | 'block' | 'any' | 'param' | 'input' | 'output';
	/** Indexes into dump.statements / children; empty for declarations, outputs and any-sources. */
	path: number[];
	span: GraphSpan;
	name: GraphSpan;
	endLine: number;
}

export interface GraphDumpRef {
	kind: 'wire' | 'edge' | 'read';
	source: string;
	target: string;
	key: string;
	name: string;
	statement: number[];
	/** Wire / read: where the source is named. Edge: the `to` name (the target). */
	span: GraphSpan;
	/** Edge only: the `from` name (absent for `*`). */
	fromSpan?: GraphSpan;
}

export interface GraphDump {
	schema: 'nodelang.graph/1';
	dump: Dump;
	nodes: GraphDumpNode[];
	refs: GraphDumpRef[];
	unresolved: { name: string; statement: number[]; span: GraphSpan }[];
}

export const graphSchema = 'nodelang.graph/1';

/** Checks the shape before anything trusts it: a CLI of another version fails here with a message, not later. */
export function readGraphDump(json: string): GraphDump {
	const value = JSON.parse(json) as Partial<GraphDump> | null;
	const fail = (what: string): never => {
		throw new Error(`nodelang graph output: ${what} (expected schema ${graphSchema}; is the CLI up to date? run install.sh)`);
	};
	if (!value || typeof value !== 'object') fail('not an object');
	if (value!.schema !== graphSchema) fail(`schema is ${JSON.stringify(value!.schema)}`);
	const dump = value!.dump;
	if (!dump || !Array.isArray(dump.statements) || !Array.isArray(dump.diags)) fail('no dump');
	if (!Array.isArray(value!.nodes) || !Array.isArray(value!.refs) || !Array.isArray(value!.unresolved)) fail('no nodes / refs / unresolved');
	for (const node of value!.nodes!) if (typeof node.id !== 'string' || !Array.isArray(node.path) || typeof node.span?.line !== 'number') fail('a node without id, path or span');
	const ids = new Set(value!.nodes!.map((node) => node.id));
	for (const ref of value!.refs!) {
		if (!['wire', 'edge', 'read'].includes(ref.kind)) fail(`a reference of kind ${JSON.stringify(ref.kind)}`);
		if (!ids.has(ref.source) || !ids.has(ref.target)) fail(`a reference to an unknown node (${ref.source} -> ${ref.target})`);
	}
	return value as GraphDump;
}
