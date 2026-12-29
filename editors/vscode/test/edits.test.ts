// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { addTransition, renameRanges } from '../src/graph/edits';
import { layoutGraph } from '../src/graph/layout';
import { buildGraph } from '../src/graph/model';
import { graphOf } from './nodelangCli';

const machine = '#! nodelang 0.5 t\nm = SM(entry: a) {\n    a = S()\n    b = S()\n    a -> b\n}\nx = X(m)\n';

test('a transition goes above the block\'s closing line, indented like its children', () => {
	const graph = graphOf(machine);
	const lines = machine.split('\n');
	const ok = addTransition(graph, lines, 'm/b', 'm/a');
	assert.deepEqual(ok, { ok: true, line: 5, text: '    b -> a\n' });
	assert.equal(lines[5], '}');
	const back = machine.split('\n');
	back.splice(5, 0, '    b -> a');
	assert.ok(graphOf(back.join('\n')).refs.some((r) => r.kind === 'edge' && r.source === 'm/b' && r.target === 'm/a'), 'the edited text parses to the new edge');
});

test('a transition is refused across blocks, twice, or to unnamed things', () => {
	const graph = graphOf(machine);
	const lines = machine.split('\n');
	assert.match((addTransition(graph, lines, 'm/a', 'x') as { reason: string }).reason, /same block/);
	assert.match((addTransition(graph, lines, 'm/a', 'm/b') as { reason: string }).reason, /exists/);
	assert.match((addTransition(graph, lines, 'm/a', 'nope') as { reason: string }).reason, /unknown/);
});

test('rename covers the declaration, wires and both edge ends; refuses clashes and bad names', () => {
	const graph = graphOf(machine);
	const result = renameRanges(graph, 'm/a', 'idle');
	assert.ok(result.ok);
	if (result.ok) {
		const lines = machine.split('\n');
		const words = result.ranges.map((r) => lines[r.line - 1].slice(r.column - 1, r.column - 1 + r.length));
		assert.ok(words.every((w) => w === 'a'), JSON.stringify(words));
		assert.equal(result.ranges.length, 3, 'declaration, entry: a, a -> b');
	}
	assert.match((renameRanges(graph, 'm/a', 'b') as { reason: string }).reason, /already exists/);
	assert.match((renameRanges(graph, 'm/a', '1bad') as { reason: string }).reason, /not a NodeLang name/);
});

test('moved boxes: a block carries its children; an edge whose ends moved apart is redrawn straight', async () => {
	const model = buildGraph(graphOf(machine), 't');
	const plain = await layoutGraph(model);
	const moved = await layoutGraph(model, { reads: false, offsets: { m: { dx: 100, dy: 50 }, 'm/b': { dx: 0, dy: 300 } } });
	const at = (g: typeof plain, id: string) => g.nodes.find((n) => n.id === id)!;
	assert.equal(at(moved, 'm').x, at(plain, 'm').x + 100);
	assert.equal(at(moved, 'm/a').x, at(plain, 'm/a').x + 100, 'a child moves with its block');
	assert.equal(at(moved, 'm/b').y, at(plain, 'm/b').y + 350, 'offsets add up');
	const ab = moved.edges.find((e) => e.source === 'm/a' && e.target === 'm/b')!;
	assert.equal(ab.points.length, 2);
	assert.ok(moved.height >= at(moved, 'm/b').y + at(moved, 'm/b').height, 'the canvas grows to fit');
});
