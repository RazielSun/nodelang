// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Mapping of the native tools' JSON-lines output into editor ranges. Nothing here reads NodeLang or NLX text itself.

export interface CliDiagnostic {
	code: string;
	severity: 'error' | 'warning';
	file: string;
	line: number; // one-based
	col: number; // one-based UTF-8 byte column
	length: number; // bytes; 0 when the tool has no span width
	message: string;
}

export interface EditorRange {
	line: number; // zero-based
	start: number; // zero-based UTF-16 index
	end: number;
}

/** One JSON object per line; blank lines are skipped and anything that is not a diagnostic object is reported, not dropped. */
export function parseDiagnosticLines(stdout: string): { diagnostics: CliDiagnostic[]; unreadable: string[] } {
	const diagnostics: CliDiagnostic[] = [];
	const unreadable: string[] = [];
	for (const raw of stdout.split(/\r?\n/)) {
		const text = raw.trim();
		if (text === '') continue;
		try {
			const value = JSON.parse(text);
			if (value && typeof value.code === 'string' && typeof value.message === 'string' && typeof value.line === 'number') {
				diagnostics.push({
					code: value.code,
					severity: value.severity === 'warning' ? 'warning' : 'error',
					file: String(value.file ?? ''),
					line: value.line,
					col: typeof value.col === 'number' ? value.col : 1,
					length: typeof value.length === 'number' ? value.length : 0,
					message: value.message,
				});
			} else unreadable.push(text);
		} catch {
			unreadable.push(text);
		}
	}
	return { diagnostics, unreadable };
}

/** Converts a one-based UTF-8 byte column on `lineText` to a zero-based UTF-16 index. Columns past the end clamp to the end. */
export function byteColumnToIndex(lineText: string, byteColumn: number): number {
	let bytes = 1;
	let index = 0;
	while (index < lineText.length && bytes < byteColumn) {
		const point = lineText.codePointAt(index)!;
		bytes += point < 0x80 ? 1 : point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;
		index += point > 0xffff ? 2 : 1;
	}
	return index;
}

/** Range for a diagnostic. A zero length highlights the rest of the line's first word, or the whole line when it is blank there. */
export function toRange(diagnostic: CliDiagnostic, lines: readonly string[]): EditorRange {
	const line = Math.max(0, Math.min(diagnostic.line - 1, Math.max(lines.length - 1, 0)));
	const text = lines[line] ?? '';
	const start = byteColumnToIndex(text, diagnostic.col);
	if (diagnostic.length > 0) {
		return { line, start, end: Math.min(text.length, byteColumnToIndex(text, diagnostic.col + diagnostic.length)) };
	}
	const word = /^[\w$.]+/.exec(text.slice(start));
	const end = word ? start + word[0].length : text.length;
	return { line, start, end: Math.max(end, Math.min(text.length, start + 1)) };
}
