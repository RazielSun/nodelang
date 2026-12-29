// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { test } from 'node:test';
import { CheckerRegistry } from '../src/checkers';
import { defaultNodeLangPath, Exec, expandWorkspace, invocation, nodeLangCheck, nodeLangFormat, nodeLangGraph, resolveNodeLangCli, runCheck } from '../src/tools';

const cli = '/p/nodelang';
const diag = JSON.stringify({ code: 'NL0003', severity: 'error', file: 'a.ng', line: 1, col: 12, length: 1, message: "unexpected character ';'" });

const mock = (stdout: string, code: number | 'missing', stderr = ''): Exec => async () => ({ stdout, stderr, code });

test('the generic CLI commands', () => {
	assert.deepEqual(nodeLangCheck('/w/a.ng', cli), { command: cli, args: ['check', '--json', '/w/a.ng'] });
	assert.deepEqual(nodeLangFormat('a = b()', cli), { command: cli, args: ['fmt', '-'], input: 'a = b()' });
	assert.deepEqual(nodeLangGraph('x', cli), { command: cli, args: ['graph', '--json', '-'], input: 'x' });
	assert.equal(expandWorkspace(defaultNodeLangPath('linux'), '/w'), '/w/Saved/NodeLang/bin/nodelang');
	assert.match(defaultNodeLangPath('win32'), /nodelang\.exe$/);
});

test('check reports tool diagnostics', async () => {
	const result = await runCheck(nodeLangCheck('/w/a.ng', cli), '/w', mock(diag + '\n', 1));
	assert.equal(result.status, 'ok');
	assert.equal(result.diagnostics[0].code, 'NL0003');
});

test('a missing binary is an error state, never an empty pass', async () => {
	const result = await runCheck(nodeLangCheck('/w/a.ng', cli), '/w', mock('', 'missing', 'ENOENT'));
	assert.equal(result.status, 'missing');
	assert.match(result.message, /not found/);
});

test('an unexpected exit code or unreadable output is a failure', async () => {
	assert.equal((await runCheck(nodeLangCheck('/w/a.ng', cli), '/w', mock('', 2, 'boom'))).status, 'failed');
	assert.equal((await runCheck(nodeLangCheck('/w/a.ng', cli), '/w', mock('garbage\n', 0))).status, 'failed');
});

test('a stale environment warning surfaces', async () => {
	const result = await runCheck({ command: '/p/dirlab.sh', args: [] }, '/w', mock('', 0, 'dirlab: warning: stale environment: tool hash 1 differs'));
	assert.equal(result.status, 'stale');
});

test('a dialect checker claims its files; every other .ng stays generic', () => {
	const generic = { source: 'nodelang', matches: () => true, command: () => ({ command: cli, args: [] }) };
	const registry = new CheckerRegistry(generic);
	const dialect = { source: 'dirlab', heavy: true, matches: (f: string) => f.endsWith('.dlg.ng'), command: () => ({ command: 'd', args: [] }) };
	const unregister = registry.register(dialect);
	assert.equal(registry.find('/w/a.dlg.ng'), dialect);
	assert.equal(registry.find('/w/a.anim.ng'), generic);
	assert.equal(registry.find('/w/a.txt'), undefined);
	unregister();
	assert.equal(registry.find('/w/a.dlg.ng'), generic);
});

test('a .ps1 runs through PowerShell, a .cmd through cmd.exe, a binary directly', () => {
	const ps = invocation({ command: 'C:\\p\\dirlab.ps1', args: ['check', '--json', 'C:\\w\\a b.dlg.ng'] }, 'win32');
	assert.equal(ps.file, 'powershell.exe');
	assert.deepEqual(ps.args.slice(-5), ['-File', 'C:\\p\\dirlab.ps1', 'check', '--json', 'C:\\w\\a b.dlg.ng']);
	assert.equal(ps.script, 'C:\\p\\dirlab.ps1');
	const cmd = invocation({ command: 'C:\\p\\dirlab.cmd', args: ['check', 'C:\\w\\a b.dlg.ng'] }, 'win32');
	assert.equal(cmd.file, 'cmd.exe');
	assert.equal(cmd.verbatim, true);
	assert.equal(cmd.args[3], '""C:\\p\\dirlab.cmd" "check" "C:\\w\\a b.dlg.ng""');
	const bin = invocation({ command: '/p/nodelang', args: ['check'] }, 'linux');
	assert.deepEqual(bin, { file: '/p/nodelang', args: ['check'], verbatim: false });
});

test('the CLI: setting, then the project build, then the packaged copy', () => {
	const has = (...paths: string[]) => (p: string) => paths.includes(p);
	assert.equal(resolveNodeLangCli('/x/nl', '/w', '/ext', has()), '/x/nl');
	assert.equal(resolveNodeLangCli('', '/w', '/ext', has('/w/Saved/NodeLang/bin/nodelang', '/ext/bin/nodelang'), 'linux'), '/w/Saved/NodeLang/bin/nodelang');
	assert.equal(resolveNodeLangCli('', '/w', '/ext', has('/ext/bin/nodelang'), 'linux'), '/ext/bin/nodelang');
	assert.equal(resolveNodeLangCli('', '/w', '/ext', has(), 'linux'), '/w/Saved/NodeLang/bin/nodelang', 'neither: the missing path names the project build');
});

test('Restricted Mode runs nothing from the workspace', () => {
	const has = (...paths: string[]) => (p: string) => paths.includes(p);
	const project = has('/w/Saved/NodeLang/bin/nodelang', '/ext/bin/nodelang');
	assert.equal(resolveNodeLangCli('', '/w', '/ext', project, 'linux', false), '/ext/bin/nodelang', 'not the project build');
	assert.equal(resolveNodeLangCli('${workspaceFolder}/tools/nl', '/w', '/ext', project, 'linux', false), '/ext/bin/nodelang', 'not a path inside the workspace');
	assert.equal(resolveNodeLangCli('/opt/nodelang', '/w', '/ext', project, 'linux', false), '/opt/nodelang', 'a user setting outside the workspace');
	assert.equal(resolveNodeLangCli('', 'C:\\w', 'C:\\ext', has(), 'win32', false), 'C:\\ext/bin/nodelang.exe');
});
