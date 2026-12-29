// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { CheckScheduler } from '../src/scheduler';

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

async function settle(scheduler: CheckScheduler): Promise<void> {
	for (let i = 0; i < 200 && !scheduler.idle(); ++i) await sleep(5);
}

test('a burst of requests for one file runs one check', async () => {
	const runs: string[] = [];
	const scheduler = new CheckScheduler(async (file) => { runs.push(file); }, () => true, 20);
	for (let i = 0; i < 5; ++i) scheduler.request('a.dlg.ng');
	await settle(scheduler);
	assert.deepEqual(runs, ['a.dlg.ng']);
});

test('a request during a run reruns the file once afterwards, never in parallel', async () => {
	let active = 0;
	let peak = 0;
	let count = 0;
	const scheduler = new CheckScheduler(async () => { active++; peak = Math.max(peak, active); count++; await sleep(40); active--; }, () => true, 5);
	scheduler.request('a.dlg.ng');
	await sleep(15);
	scheduler.request('a.dlg.ng');
	await sleep(15);
	scheduler.request('a.dlg.ng');
	await settle(scheduler);
	assert.equal(peak, 1);
	assert.equal(count, 2);
});

test('heavy (dirlab) checks of different files run one at a time; light ones do not wait', async () => {
	let heavyActive = 0;
	let heavyPeak = 0;
	const order: string[] = [];
	const scheduler = new CheckScheduler(async (file) => {
		if (file.endsWith('.dlg.ng')) { heavyActive++; heavyPeak = Math.max(heavyPeak, heavyActive); await sleep(30); heavyActive--; }
		order.push(file);
	}, (file) => file.endsWith('.dlg.ng'), 5);
	scheduler.request('a.dlg.ng');
	scheduler.request('b.dlg.ng');
	scheduler.request('c.ng');
	await settle(scheduler);
	assert.equal(heavyPeak, 1);
	assert.equal(order[0], 'c.ng');
	assert.equal(order.length, 3);
});

test('cancel drops a pending request', async () => {
	const runs: string[] = [];
	const scheduler = new CheckScheduler(async (file) => { runs.push(file); }, () => false, 20);
	scheduler.request('a.ng');
	scheduler.cancel('a.ng');
	await sleep(40);
	assert.deepEqual(runs, []);
});
