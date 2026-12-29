// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { byteColumnToIndex, parseDiagnosticLines, toRange } from '../src/diagnostics';

const line = (extra: object = {}) =>
	JSON.stringify({ code: 'DL4171', severity: 'error', file: '/x/a.director.ng', line: 4, col: 1, length: 0, message: "argument 'input' must be one of: full, look, none", ...extra });

test('maps JSON lines to diagnostics', () => {
	const { diagnostics, unreadable } = parseDiagnosticLines(`${line()}\n\n${line({ severity: 'warning', code: 'NL0003' })}\n`);
	assert.equal(unreadable.length, 0);
	assert.equal(diagnostics.length, 2);
	assert.equal(diagnostics[0].code, 'DL4171');
	assert.equal(diagnostics[0].severity, 'error');
	assert.equal(diagnostics[1].severity, 'warning');
});

test('reports unreadable output instead of dropping it', () => {
	const { diagnostics, unreadable } = parseDiagnosticLines(`${line()}\nnot json\n{"x":1}`);
	assert.equal(diagnostics.length, 1);
	assert.deepEqual(unreadable, ['not json', '{"x":1}']);
});

test('byte columns map to UTF-16 indexes', () => {
	assert.equal(byteColumnToIndex('héllo wörld', 1), 0);
	assert.equal(byteColumnToIndex('héllo wörld', 4), 2);
	assert.equal(byteColumnToIndex('héllo wörld', 8), 6);
	assert.equal(byteColumnToIndex('a😀b', 6), 3);
	assert.equal(byteColumnToIndex('ab', 99), 2);
});

test('zero length highlights the word at the column; explicit length is honoured', () => {
	const lines = ['#! nodelang 0.4', 'bad = profile(input: sometimes)'];
	assert.deepEqual(toRange({ code: 'c', severity: 'error', file: '', line: 2, col: 1, length: 0, message: '' }, lines), { line: 1, start: 0, end: 3 });
	assert.deepEqual(toRange({ code: 'c', severity: 'error', file: '', line: 2, col: 7, length: 7, message: '' }, lines), { line: 1, start: 6, end: 13 });
	assert.deepEqual(toRange({ code: 'c', severity: 'error', file: '', line: 99, col: 1, length: 0, message: '' }, lines).line, 1);
});
