// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// The real nodelang CLI for the tests: $NODELANG_CLI (run_tests.sh builds one), else bin/nodelang here. Graph tests read the library's own output, never a hand-kept copy.
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { GraphDump, readGraphDump } from '../src/graph/dump';

const root = join(__dirname, '..', '..');
export const corpus = join(root, '..', '..', 'spec', 'corpus');

export function cliPath(): string {
	const cli = process.env.NODELANG_CLI || join(root, 'bin', process.platform === 'win32' ? 'nodelang.exe' : 'nodelang');
	if (!existsSync(cli)) throw new Error(`nodelang CLI not found at ${cli}: use run_tests.sh, or set NODELANG_CLI`);
	return cli;
}

export function graphOf(text: string): GraphDump {
	let stdout: string;
	try {
		stdout = execFileSync(cliPath(), ['graph', '--json', '-'], { input: text, encoding: 'utf8' });
	} catch (error) {
		// Exit 1 = the input has errors; the graph is still on stdout.
		const failed = error as { status?: number; stdout?: string };
		if (failed.status !== 1 || !failed.stdout) throw error;
		stdout = failed.stdout;
	}
	return readGraphDump(stdout);
}

export function graphOfCorpus(name: string): GraphDump {
	return graphOf(readFileSync(join(corpus, `${name}.ng`), 'utf8'));
}
