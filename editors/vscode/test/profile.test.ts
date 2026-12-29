// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { layoutGraph } from '../src/graph/layout';
import { buildGraph, flatten, GraphModel, nodeAtLine } from '../src/graph/model';
import { graphOfCorpus } from './nodelangCli';
import { applyProfile, parseProfile, profileFolded } from '../src/graph/profile';
import { scanProfiles } from '../src/graph/profiles';

// A copy of the AniMantis dialect extension's data files, so the tests need no other plugin.
const animantisDir = join(__dirname, '..', '..', 'test', 'fixtures', 'dialect');
const animantis = parseProfile(JSON.parse(readFileSync(join(animantisDir, 'animantis.profile.json'), 'utf8')), 'animantis');

function load(name: string): GraphModel {
	return buildGraph(graphOfCorpus(name), name);
}

test('a broken profile names the problem', () => {
	assert.throws(() => parseProfile({}, 'p'), /"id"/);
	assert.throws(() => parseProfile({ id: 'x', hide: 'a' }, 'p'), /hide/);
	assert.throws(() => parseProfile({ id: 'x', types: { s: { color: '#f00' } } }, 'p'), /color/);
	assert.throws(() => parseProfile({ id: 'x', types: { s: { layout: 'grid' } } }, 'p'), /layout/);
	assert.throws(() => parseProfile({ id: 'x', extra: 1 }, 'p'), /extra/);
});

test('the shipped AniMantis profile is found through its package.json, without activating anything', () => {
	const pkg = JSON.parse(readFileSync(join(animantisDir, 'package.json'), 'utf8'));
	const scan = scanProfiles([{ id: 'razielsun.animantis-vscode', extensionPath: animantisDir, packageJSON: pkg }, { id: 'other', extensionPath: '/x', packageJSON: {} }]);
	assert.deepEqual(scan.problems, []);
	assert.ok(scan.profiles.get('animantis'));
	assert.ok(scan.schemas.get('animantis')?.types.has('state_machine'), 'the schema rides along');
	const broken = scanProfiles([{ id: 'bad', extensionPath: '/x', packageJSON: { contributes: { nodelangDialects: [{ id: 'a', profile: 'p.json' }] } } }], () => '{"id":"b"}');
	assert.match(broken.problems[0], /differs/);
});

test('AniMantis: header and resources hidden, clips drawn inside their states, machine styled', () => {
	const raw = load('blocks');
	assert.equal(raw.dialect, '');
	const shown = applyProfile(raw, animantis);
	const ids = flatten(shown.nodes).map((node) => node.id);
	assert.ok(!ids.includes('animantis'), 'the animantis(version) header box is hidden');
	assert.ok(!ids.includes('graph/Idle'), 'the clip that only feeds a state is drawn inside it');
	const state = flatten(shown.nodes).find((node) => node.id === 'graph/Main/Idle')!;
	assert.ok(state.rows.some((row) => row.startsWith('▸ Idle') && row.includes('sequence')));
	assert.ok(state.rows.some((row) => row.trim() === 'asset: IdleClip'));
	assert.equal(state.style?.shape, 'state');
	assert.equal(flatten(shown.nodes).find((node) => node.id === 'graph/Main')!.style?.layout, 'machine');
	assert.ok(!shown.edges.some((edge) => edge.source === 'graph/Idle' || edge.target === 'graph/Idle'));
	// The cursor on the inlined clip's line finds the state it is drawn in.
	assert.equal(nodeAtLine(shown, 8)?.id, 'graph/Main/Idle');
	assert.deepEqual(profileFolded(raw, animantis), ['inputs'], 'the profile folds inputs whatever its length');
	assert.equal(raw.nodes.length, applyProfile(raw, parseProfile({ id: 'x' }, 'p')).nodes.length, 'an empty profile changes nothing');
});

test('a clip feeding two places stays its own box', () => {
	const model = applyProfile(load('blocks'), parseProfile({ id: 'a', inline: ['Box'] }, 'p'));
	assert.ok(flatten(model.nodes).some((node) => node.id === 'graph/Inline'), 'a block is never inlined');
});

test('a state machine is laid out on its own with curved transitions', async () => {
	const shown = applyProfile(load('blocks'), animantis);
	const placed = await layoutGraph(shown);
	const transitions = placed.edges.filter((edge) => edge.kind === 'edge');
	assert.ok(transitions.length > 0 && transitions.every((edge) => edge.curve), 'transitions inside a machine are splines');
	assert.ok(placed.edges.filter((edge) => edge.kind === 'wire').every((edge) => !edge.curve));
	const machine = placed.nodes.find((node) => node.id === 'graph/Main')!;
	for (const node of placed.nodes.filter((n) => n.id.startsWith('graph/Main/'))) {
		assert.ok(node.x >= machine.x && node.y >= machine.y && node.x + node.width <= machine.x + machine.width + 0.5, `${node.id} inside the machine`);
	}
});
