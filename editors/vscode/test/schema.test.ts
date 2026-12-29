// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { completionContext, completions, dialectOf, hoverText, parseSchema } from '../src/schema';

const animantisDir = join(__dirname, '..', '..', 'test', 'fixtures', 'dialect');
const schema = parseSchema(JSON.parse(readFileSync(join(animantisDir, 'animantis.schema.json'), 'utf8')), 'animantis');
const labels = (before: string) => {
	const context = completionContext(before);
	return context ? completions(schema, context).map((c) => c.label) : [];
};

test('a broken schema names the problem', () => {
	assert.throws(() => parseSchema({}, 's'), /schema is/);
	assert.throws(() => parseSchema({ schema: 'nodelang.schema/1', dialect: 'x', types: { a: { doc: 1, args: [] } } }, 's'), /types\.a/);
	assert.throws(() => parseSchema({ schema: 'nodelang.schema/1', types: {} }, 's'), /dialect/);
});

test('the shipped AniMantis schema covers its node types', () => {
	assert.equal(schema.dialect, 'animantis');
	assert.ok(schema.types.get('sequence')?.args.includes('path'));
	assert.ok(!schema.types.get('sequence')?.args.includes('id'), 'id is the statement name');
	assert.deepEqual(schema.edge?.args, ['blend', 'curve', 'mode', 'profile', 'when']);
});

test('the header names the dialect', () => {
	assert.equal(dialectOf('#! nodelang 0.5 animantis'), 'animantis');
	assert.equal(dialectOf('﻿#! nodelang 0.5 directorlab 2'), 'directorlab');
	assert.equal(dialectOf('a = b()'), '');
});

test('types complete after "Name =" and at a statement start, not inside a list', () => {
	assert.ok(labels('graph {\n  Idle = seq').includes('sequence'));
	assert.ok(labels('inputs {\n  ').includes('float'));
	assert.deepEqual(labels('x = sequence(path: a, loop: tr'), []);
	assert.deepEqual(labels('x = sequence(path: a) wh'), []);
});

test('keys complete in a type\'s list, skipping the ones already written', () => {
	const keys = labels('Idle = sequence(path: /Game/A, ');
	assert.ok(keys.includes('loop') && !keys.includes('path'));
	assert.ok(labels('Idle = sequence(\n    pl').includes('play_rate'), 'a list may span lines');
	assert.ok(labels('Idle = sequence(path: "a(b", ').includes('loop'));
});

test('an edge list completes the edge keys; NLX groups and calls complete nothing', () => {
	assert.deepEqual(labels('    Idle -> Move ('), ['blend', 'curve', 'mode', 'profile', 'when']);
	assert.deepEqual(labels('    Idle -> Move (when: x, '), ['blend', 'curve', 'mode', 'profile']);
	assert.deepEqual(labels('    Idle -> Move (when: (a or '), []);
	assert.deepEqual(labels('x = blend2(a: A, b: B, alpha: clamp('), []);
});

test('hover explains types and keys from the schema only', () => {
	assert.match(hoverText(schema, 'Idle = seq', 'uence(path: a)') ?? '', /\*\*sequence\*\* — AniMantis node \(format 1\)/);
	assert.match(hoverText(schema, 'Idle = sequence(pa', 'th: a)') ?? '', /argument of \*\*sequence\*\*/);
	assert.match(hoverText(schema, '  A -> B (wh', 'en: x)') ?? '', /AniMantis transition/);
	assert.equal(hoverText(schema, 'Idle = sequence(nope', ': a)'), undefined);
	assert.equal(hoverText(schema, 'Ide', 'le = sequence()'), undefined);
});
