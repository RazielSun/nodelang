// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Dialect schemas: which statement types a dialect has and which argument keys each takes, for completion and hover.
// A dialect extension declares it next to its graph profile:
//   "contributes": { "nodelangDialects": [{ "id": "animantis", "profile": "...", "schema": "./animantis.schema.json" }] }
// The file is generated from the dialect's own compiler (AniMantis: the AniMantisNodeLang.Schema spec), never written by
// hand. Pure functions over text, so they are tested without VS Code; the cursor context is lexical, because completion
// runs while the line is still half typed and does not parse.

export const schemaVersion = 'nodelang.schema/1';

export interface SchemaType {
	doc: string;
	args: string[];
}

export interface DialectSchema {
	dialect: string;
	types: Map<string, SchemaType>;
	/** The argument list of `A -> B (...)`, when the dialect has edges. */
	edge?: SchemaType;
}

/** Validates a parsed schema file; throws with the offending path. */
export function parseSchema(raw: unknown, where: string): DialectSchema {
	const fail = (message: string): never => {
		throw new Error(`${where}: ${message}`);
	};
	const isObject = (value: unknown): value is Record<string, unknown> => typeof value === 'object' && value !== null && !Array.isArray(value);
	const readType = (value: unknown, path: string): SchemaType => {
		if (!isObject(value) || typeof value.doc !== 'string' || !Array.isArray(value.args) || !value.args.every((a) => typeof a === 'string')) {
			return fail(`${path} needs "doc" (text) and "args" (list of names)`);
		}
		return { doc: value.doc, args: value.args as string[] };
	};
	if (!isObject(raw)) return fail('a schema is a JSON object');
	if (raw.schema !== schemaVersion) return fail(`schema is ${JSON.stringify(raw.schema)}, expected ${schemaVersion}`);
	if (typeof raw.dialect !== 'string' || raw.dialect === '') return fail('"dialect" is required');
	if (!isObject(raw.types)) return fail('"types" must be an object');
	const types = new Map<string, SchemaType>();
	for (const [name, value] of Object.entries(raw.types)) types.set(name, readType(value, `types.${name}`));
	return { dialect: raw.dialect, types, edge: raw.edge === undefined ? undefined : readType(raw.edge, 'edge') };
}

/** The dialect a file names in its header (`#! nodelang 0.5 animantis`); '' without one. */
export function dialectOf(firstLine: string): string {
	const match = /^﻿?#!\s*nodelang\s+\d+\.\d+\s+([A-Za-z_][A-Za-z0-9_]*)/.exec(firstLine);
	return match ? match[1] : '';
}

/** An open argument list: whose it is and the keys already written in it. */
interface Frame {
	/** A statement type, `->` for an edge's list, '' for anything else (an NLX group, a function call, a list). */
	owner: string;
	used: string[];
}

const identifierChar = /[A-Za-z0-9_]/;

/** The open `(`/`[` lists at the end of `text` (innermost last). Strings and `#` comments are skipped. */
function openLists(text: string): Frame[] {
	const frames: Frame[] = [];
	let lineStart = 0;
	let edgeOnLine = false;
	for (let i = 0; i < text.length; ++i) {
		const c = text[i];
		if (c === '\n') {
			lineStart = i + 1;
			if (frames.length === 0) edgeOnLine = false;
			continue;
		}
		if (c === '"') {
			for (++i; i < text.length && text[i] !== '"'; ++i) if (text[i] === '\\') ++i;
			continue;
		}
		if (c === '#') {
			while (i + 1 < text.length && text[i + 1] !== '\n') ++i;
			continue;
		}
		if (c === '-' && text[i + 1] === '>' && frames.length === 0) edgeOnLine = true;
		if (c === '(' || c === '[') {
			frames.push({ owner: c === '(' ? ownerBefore(text, lineStart, i, frames.length === 0 && edgeOnLine) : '', used: [] });
			continue;
		}
		if ((c === ')' || c === ']') && frames.length > 0) {
			frames.pop();
			continue;
		}
		if (c === ':' && frames.length > 0) {
			const key = wordBefore(text, i);
			if (key) frames[frames.length - 1].used.push(key);
		}
	}
	return frames;
}

function wordBefore(text: string, end: number): string {
	let e = end;
	while (e > 0 && (text[e - 1] === ' ' || text[e - 1] === '\t')) --e;
	let s = e;
	while (s > 0 && identifierChar.test(text[s - 1])) --s;
	return text.slice(s, e);
}

/** `Name = type(` and `type(` at the start of a statement name the type; the first `(` after `A -> B` is the edge's. */
function ownerBefore(text: string, lineStart: number, open: number, edge: boolean): string {
	if (edge) return '->';
	const word = wordBefore(text, open);
	if (!word) return '';
	const before = text.slice(lineStart, open - word.length).trimEnd();
	return before === '' || /(^|[^=!<>])=$/.test(before) ? word : '';
}

export type CompletionContext = { kind: 'type' } | { kind: 'key'; owner: string; used: string[] };

/** What may be completed at the end of `before` (the document up to the cursor). */
export function completionContext(before: string): CompletionContext | undefined {
	let start = before.length;
	while (start > 0 && identifierChar.test(before[start - 1])) --start;
	const frames = openLists(before.slice(0, start));
	let p = start;
	while (p > 0 && (before[p - 1] === ' ' || before[p - 1] === '\t')) --p;
	let q = p;
	while (q > 0 && /\s/.test(before[q - 1])) --q;
	const previous = before[q - 1];
	if (frames.length === 0) {
		const lineStart = before.lastIndexOf('\n', p - 1) + 1;
		const head = before.slice(lineStart, p);
		// `Name = |` or a statement that starts with its type (`inputs {`, `animantis(version: 2)`).
		if (/^\s*[A-Za-z_][A-Za-z0-9_]*\s*=$/.test(head) || /^\s*$/.test(head)) return { kind: 'type' };
		return undefined;
	}
	const frame = frames[frames.length - 1];
	if (frame.owner !== '' && (previous === '(' || previous === ',')) return { kind: 'key', owner: frame.owner, used: frame.used };
	return undefined;
}

export interface CompletionEntry {
	label: string;
	kind: 'type' | 'key';
	detail: string;
}

export function completions(schema: DialectSchema, context: CompletionContext): CompletionEntry[] {
	if (context.kind === 'type') return [...schema.types].map(([label, type]) => ({ label, kind: 'type', detail: type.doc }));
	const owner = context.owner === '->' ? schema.edge : schema.types.get(context.owner);
	if (!owner) return [];
	const of = context.owner === '->' ? owner.doc : `argument of ${context.owner}`;
	return owner.args.filter((arg) => !context.used.includes(arg)).map((label) => ({ label, kind: 'key', detail: of }));
}

/** Hover text (markdown) for the word ending at `before`'s end and continuing with `after`, or undefined. */
export function hoverText(schema: DialectSchema, before: string, after: string): string | undefined {
	let s = before.length;
	while (s > 0 && identifierChar.test(before[s - 1])) --s;
	const tail = /^[A-Za-z0-9_]*/.exec(after)?.[0] ?? '';
	const word = before.slice(s) + tail;
	if (!word) return undefined;
	const next = after.slice(tail.length).trimStart()[0];
	if (next === '(' || next === '{') {
		const frames = openLists(before.slice(0, s));
		const type = frames.length === 0 ? schema.types.get(word) : undefined;
		if (!type) return undefined;
		return `**${word}** — ${type.doc}\n\n${type.args.length ? `Arguments: ${type.args.map((a) => `\`${a}\``).join(', ')}` : 'No arguments.'}`;
	}
	if (next === ':') {
		const frames = openLists(before.slice(0, s));
		const owner = frames[frames.length - 1]?.owner;
		if (!owner) return undefined;
		const type = owner === '->' ? schema.edge : schema.types.get(owner);
		if (!type?.args.includes(word)) return undefined;
		return `\`${word}\` — ${owner === '->' ? type.doc : `argument of **${owner}** (${type.doc})`}`;
	}
	return undefined;
}
