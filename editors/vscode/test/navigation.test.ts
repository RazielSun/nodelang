// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { definitionOf, nodeAt, outline, referencesTo } from '../src/navigation';
import { graphOf } from './nodelangCli';

const text = '#! nodelang 0.5 t\nspeed = Input()\nm = Machine(entry: idle) {\n  idle = State(speed)\n  run = State(speed)\n  idle -> run (when: speed > 1)\n}\nout = Out(m)\n';
const lines = text.split('\n');
const graph = graphOf(text);

test('outline: statements nested by block, names selected exactly', () => {
	const symbols = outline(graph, lines);
	assert.deepEqual(symbols.map((s) => s.name), ['speed', 'm', 'out']);
	const machine = symbols[1];
	assert.deepEqual(machine.children.map((s) => s.name), ['idle', 'run']);
	assert.equal(machine.detail, 'Machine');
	assert.deepEqual(machine.range, { startLine: 2, endLine: 6 });
	const idle = machine.children[0].selection;
	assert.equal(lines[idle.line].slice(idle.start, idle.end), 'idle');
});

test('definition from a wire, an edge end and an expression read', () => {
	const at = (line: number, word: string) => nodeAt(graph, lines, line, lines[line].indexOf(word) + 1);
	assert.equal(at(3, 'speed')?.id, 'speed', 'wire State(speed)');
	assert.equal(at(5, 'run')?.id, 'm/run', 'edge end');
	assert.equal(at(5, 'speed >')?.id, 'speed', 'read inside when:');
	const def = definitionOf(at(7, 'm)')!, lines);
	assert.equal(def.line, 2);
	assert.equal(lines[2].slice(def.start, def.end), 'm');
});

test('references: every place that names the node, declaration on request', () => {
	const refs = referencesTo(graph, lines, 'speed', false);
	assert.equal(refs.length, 3, 'two wires and one read');
	for (const r of refs) assert.equal(lines[r.line].slice(r.start, r.end), 'speed');
	assert.equal(referencesTo(graph, lines, 'speed', true).length, 4);
	assert.deepEqual(referencesTo(graph, lines, 'm/idle', false).map((r) => r.line).sort(), [2, 5], 'entry: idle and the edge start');
});
