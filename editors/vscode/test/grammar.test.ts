// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import * as oniguruma from 'vscode-oniguruma';
import * as textmate from 'vscode-textmate';

// The NodeLang 0.5 TextMate grammar, tokenized by the same engine VS Code uses (vscode-textmate + Oniguruma).
const root = join(__dirname, '..', '..');

async function loadGrammar(): Promise<textmate.IGrammar> {
	const wasm = readFileSync(require.resolve('vscode-oniguruma/release/onig.wasm'));
	await oniguruma.loadWASM(wasm.buffer.slice(wasm.byteOffset, wasm.byteOffset + wasm.byteLength) as ArrayBuffer);
	const registry = new textmate.Registry({
		onigLib: Promise.resolve({
			createOnigScanner: (patterns: string[]) => new oniguruma.OnigScanner(patterns),
			createOnigString: (text: string) => new oniguruma.OnigString(text),
		}),
		loadGrammar: async (scope) => scope === 'source.nodelang'
			? textmate.parseRawGrammar(readFileSync(join(root, 'syntaxes', 'nodelang.tmLanguage.json'), 'utf8'), 'nodelang.tmLanguage.json')
			: null,
	});
	const grammar = await registry.loadGrammar('source.nodelang');
	assert.ok(grammar);
	return grammar;
}

/** Each [text, innermost scope] of every line, whitespace-only tokens dropped. */
async function tokenize(source: string): Promise<Array<[string, string]>> {
	const grammar = await loadGrammar();
	const out: Array<[string, string]> = [];
	let stack = textmate.INITIAL;
	for (const line of source.split('\n')) {
		const result = grammar.tokenizeLine(line, stack);
		for (const token of result.tokens) {
			const text = line.slice(token.startIndex, token.endIndex);
			if (text.trim() !== '') out.push([text.trim(), token.scopes[token.scopes.length - 1]]);
		}
		stack = result.ruleStack;
	}
	return out;
}

function scopeOf(tokens: Array<[string, string]>, text: string): string | undefined {
	return tokens.find(([t]) => t === text)?.[1];
}

test('the header names grammar version, dialect and dialect version', async () => {
	const tokens = await tokenize('#! nodelang 0.5 animantis 2\nx = idle()');
	assert.equal(scopeOf(tokens, 'nodelang'), 'keyword.other.header.nodelang');
	assert.equal(scopeOf(tokens, '0.5'), 'constant.numeric.version.nodelang');
	assert.equal(scopeOf(tokens, 'animantis'), 'entity.name.namespace.dialect.nodelang');
	assert.equal(scopeOf(tokens, '2'), 'constant.numeric.version.nodelang');
});

test('a ## line is documentation, a # line a comment', async () => {
	const tokens = await tokenize('## Plays the idle loop.\n# note\nidle = clip(asset: /Game/A/B.B)');
	assert.equal(scopeOf(tokens, '## Plays the idle loop.'), 'comment.block.documentation.nodelang');
	assert.equal(scopeOf(tokens, '# note'), 'comment.line.number-sign.nodelang');
});

test('node name, type, named args, asset path and @pos', async () => {
	const tokens = await tokenize('idle = clip(asset: /Game/Anims/Idle.Idle, rate: 1.5e0) @pos(10, -20)');
	assert.equal(scopeOf(tokens, 'idle'), 'entity.name.tag.nodelang');
	assert.equal(scopeOf(tokens, 'clip'), 'entity.name.function.nodelang');
	assert.equal(scopeOf(tokens, 'asset'), 'variable.parameter.nodelang');
	assert.equal(scopeOf(tokens, '/Game/Anims/Idle.Idle'), 'constant.other.path.nodelang');
	assert.equal(scopeOf(tokens, '1.5e0'), 'constant.numeric.nodelang');
	assert.equal(scopeOf(tokens, '@pos'), 'keyword.other.pos.nodelang');
	assert.equal(scopeOf(tokens, '-20'), 'constant.numeric.nodelang');
});

test('unquoted expressions: operators, word operators, $ names, NLX strings', async () => {
	const tokens = await tokenize("walk -> run(when: Speed >= 300 and not $Downed, say: 'Bob, the second')");
	assert.equal(scopeOf(tokens, '->'), 'keyword.operator.edge.nodelang');
	assert.equal(scopeOf(tokens, '>='), 'keyword.operator.comparison.nodelang');
	assert.equal(scopeOf(tokens, 'and'), 'keyword.operator.word.nodelang');
	assert.equal(scopeOf(tokens, 'not'), 'keyword.operator.word.nodelang');
	assert.equal(scopeOf(tokens, '$Downed'), 'variable.other.dollar.nodelang');
	assert.equal(scopeOf(tokens, "'Bob, the second'"), 'string.quoted.single.nlx.nodelang');
	assert.equal(scopeOf(tokens, '300'), 'constant.numeric.nodelang');
});

test('declarations, kebab-case names, any source and the empty slot', async () => {
	const tokens = await tokenize('param speed: float = 2\nis-falling = check(_)\n* -> idle');
	assert.equal(scopeOf(tokens, 'param'), 'storage.type.declaration.nodelang');
	assert.equal(scopeOf(tokens, 'is-falling'), 'entity.name.tag.nodelang');
	assert.equal(scopeOf(tokens, '_'), 'variable.language.empty-slot.nodelang');
	assert.equal(scopeOf(tokens, '*'), 'variable.language.any-source.nodelang');
});

test('a () -less block opener names its type; a body is a string', async () => {
	const tokens = await tokenize('main = state_machine {\n  idle = clip """\n  raw\n  """\n}');
	assert.equal(scopeOf(tokens, 'state_machine'), 'entity.name.function.nodelang');
	assert.equal(scopeOf(tokens, 'raw'), 'string.quoted.triple.nodelang');
});

test('every corpus file tokenizes without throwing', async () => {
	const corpus = join(root, '..', '..', 'spec', 'corpus');
	const { readdirSync } = await import('node:fs');
	const files = readdirSync(corpus).filter((f) => f.endsWith('.ng'));
	assert.ok(files.length > 10);
	for (const file of files) await tokenize(readFileSync(join(corpus, file), 'utf8'));
});
