// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { readdirSync } from 'node:fs';
import { test } from 'node:test';
import { layoutGraph } from '../src/graph/layout';
import { buildGraph, defaultFolded, flatten, GraphModel, nodeAtLine } from '../src/graph/model';
import { corpus, graphOf, graphOfCorpus } from './nodelangCli';
import { readGraphDump } from '../src/graph/dump';


function load(name: string): GraphModel {
	return buildGraph(graphOfCorpus(name), name);
}

const edges = (model: GraphModel, kind?: string) =>
	model.edges.filter((edge) => !kind || edge.kind === kind).map((edge) => `${edge.source} -> ${edge.target}${edge.label ? ` [${edge.label}]` : ''}`);

test('blocks are containers with their own scope; edge statements and * become transitions', () => {
	const model = load('blocks');
	const ids = flatten(model.nodes).map((node) => node.id);
	assert.ok(ids.includes('graph/Main/Idle') && ids.includes('graph/Idle'), 'the two Idle nodes live in different scopes');
	assert.ok(ids.includes('graph/Main/*'));
	const transitions = edges(model, 'edge');
	assert.ok(transitions.includes('graph/Main/Idle -> graph/Main/Move [Speed > 10]'), 'the label is the condition');
	assert.ok(transitions.includes('graph/Main/* -> graph/Main/Idle [Falling]'));
	const detail = model.edges.find((edge) => edge.label === 'Speed > 10')!.detail;
	assert.equal(detail, 'when: Speed > 10, blend: 0.2', 'the tooltip keeps every arg');
	// `Idle = state(Idle)`: a node never references itself, so the state's arg is the outer clip.
	assert.ok(edges(model, 'wire').includes('graph/Idle -> graph/Main/Idle'));
	// The edge statements name the states in Main's scope, never the outer clip.
	assert.ok(!transitions.some((edge) => edge.startsWith('graph/Idle ')));
});

test('declarations become pins; positional and input.X args become wires', () => {
	const model = load('decls');
	assert.deepEqual(edges(model, 'wire').sort(), ['input:Surface -> pts', 'keep -> output:Points', 'pts -> keep', 'pts -> output:pts'].sort());
	const pts = flatten(model.nodes).find((node) => node.id === 'pts')!;
	assert.deepEqual(pts.rows, ['PointsPerSquaredMeter: 0.05'], 'a wired arg is an edge, not a row');
});

test('values: named wires, kebab names, and a list or map of names wires each item', () => {
	const model = load('values');
	const wires = edges(model, 'wire');
	assert.ok(wires.includes('a -> kebab-name [in-point]'));
	assert.ok(wires.includes('b -> d [named]'));
	const literals = load('literals');
	assert.equal(edges(literals).length, 0, 'literals name no node: no edges');
});

test('the line map finds the innermost node at a line', () => {
	const model = load('blocks');
	assert.equal(nodeAtLine(model, 11)?.id, 'graph/Main/Move');
	assert.equal(nodeAtLine(model, 13)?.id, 'graph/Main');
	assert.equal(nodeAtLine(model, 1), undefined);
});

test('a dump with diagnostics carries them as errors', () => {
	const model = load('err_blocks');
	assert.ok(model.errors.length > 0);
	assert.ok(model.errors.every((error) => error.line > 0 && error.message.length > 0));
});

test('layout places every node and routes every edge with absolute points inside the canvas', async () => {
	const model = load('blocks');
	const placed = await layoutGraph(model);
	assert.equal(placed.nodes.length, flatten(model.nodes).length);
	assert.equal(placed.edges.length, model.edges.filter((edge) => edge.kind !== 'read').length);
	for (const edge of placed.edges) {
		assert.ok(edge.points.length >= 2, `${edge.id} is routed`);
		for (const point of edge.points) assert.ok(point.x >= 0 && point.y >= 0 && point.x <= placed.width && point.y <= placed.height);
	}
	const machine = placed.nodes.find((node) => node.id === 'graph/Main')!;
	const state = placed.nodes.find((node) => node.id === 'graph/Main/Move')!;
	assert.ok(state.x >= machine.x && state.x + state.width <= machine.x + machine.width, 'a state sits inside its machine');
	assert.ok(machine.container && !state.container);
});

test('reads are left out by default and drawn on request', async () => {
	const model = load('blocks');
	const reads = model.edges.filter((edge) => edge.kind === 'read').length;
	assert.ok(reads > 0, 'when: Speed > 10 reads an input');
	const placed = await layoutGraph(model, { reads: true });
	assert.equal(placed.edges.length, model.edges.length);
});

test('every corpus dump builds and lays out', async () => {
	for (const file of readdirSync(corpus).filter((name) => name.endsWith('.ng'))) {
		const name = file.slice(0, -3);
		const model = load(name);
		const placed = await layoutGraph(model);
		assert.equal(placed.nodes.length, flatten(model.nodes).length, name);
	}
});

test('a folded block is one box listing its children; its edges attach to it and name the hidden end', async () => {
	const model = load('blocks');
	const placed = await layoutGraph(model, { reads: true, folded: new Set(['inputs']) });
	const inputs = placed.nodes.find((node) => node.id === 'inputs')!;
	assert.ok(inputs.folded && inputs.foldable && !inputs.container);
	assert.ok(inputs.rows.some((row) => row.startsWith('Speed')) && inputs.rows.some((row) => row.startsWith('Falling')));
	assert.ok(!placed.nodes.some((node) => node.id.startsWith('inputs/')), 'children are not drawn');
	const fromInputs = placed.edges.filter((edge) => edge.source === 'inputs');
	assert.ok(fromInputs.length > 0 && fromInputs.every((edge) => /^(Speed|Falling)\b/.test(edge.label)), 'labels name the input');
});

test('long declaration lists start folded; short ones and flows do not', () => {
	assert.deepEqual(defaultFolded(load('blocks')), [], 'two inputs stay open');
	const many = buildGraph(graphOf(`inputs {\n${Array.from({ length: 6 }, (_, i) => `  I${i} = float()`).join('\n')}\n}\n`), 'many');
	assert.deepEqual(defaultFolded(many), ['inputs']);
});

test('expressions read through NLX: `is-falling` is two names (subtraction), not one', () => {
	const model = buildGraph(graphOf('#! nodelang 0.5 t\nis = A()\nfalling = B()\nc = C(when: is-falling > 0)\n'), 't');
	const reads = model.edges.filter((edge) => edge.kind === 'read').map((edge) => `${edge.source} -> ${edge.target}`).sort();
	assert.deepEqual(reads, ['falling -> c', 'is -> c']);
});

test('a broken buffer still draws what parsed and carries the parser messages', () => {
	const model = buildGraph(graphOf('#! nodelang 0.5 t\na = A()\nb = B(a\nc = C(a)\n'), 't');
	assert.ok(model.errors.length > 0 && model.errors.every((error) => error.message && error.message !== 'undefined'));
	assert.ok(flatten(model.nodes).some((node) => node.id === 'a'));
});

test('a CLI of another version is refused with a clear message', () => {
	assert.throws(() => readGraphDump('{"statements":[]}'), /schema/);
	assert.throws(() => readGraphDump('{"schema":"nodelang.graph/1","dump":{"statements":[],"diags":[]},"nodes":[],"refs":[{"kind":"wire","source":"x","target":"y"}],"unresolved":[]}'), /unknown node/);
});
