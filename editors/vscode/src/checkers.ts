// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Which tool checks a file. A dialect extension registers a checker for its own files (DirectorLab: `.dlg.ng`,
// `.director.ng` through dirlab); every other `.ng` goes to the generic nodelang CLI. One set of diagnostics per file.
import { CheckResult, ToolRun } from './tools';

export interface Checker {
	/** Shown as the diagnostic source in Problems. */
	source: string;
	matches(fileName: string): boolean;
	/** `folder` is the file's workspace folder (or its directory). */
	command(fileName: string, folder: string): ToolRun;
	/** Heavy tools (one editor start per run) are queued one at a time. */
	heavy?: boolean;
	/** Added in extension 0.6: run the check itself (a dialect that shares one tool run between its check and its graph).
	 *  When present, `command` is not used. */
	run?(fileName: string, folder: string): Promise<CheckResult>;
}

export class CheckerRegistry {
	private readonly dialects: Checker[] = [];

	constructor(private readonly generic: Checker) {}

	register(checker: Checker): () => void {
		this.dialects.push(checker);
		return () => {
			const index = this.dialects.indexOf(checker);
			if (index >= 0) this.dialects.splice(index, 1);
		};
	}

	/** The last registered dialect checker that claims the file, else the generic one for any `.ng`. */
	find(fileName: string): Checker | undefined {
		for (let i = this.dialects.length - 1; i >= 0; --i) if (this.dialects[i].matches(fileName)) return this.dialects[i];
		return fileName.endsWith('.ng') ? this.generic : undefined;
	}
}
