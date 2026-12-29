// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// When checks run. Every dirlab call starts a whole UnrealEditor-Cmd, so open/save storms must not start one each:
// a file's requests are debounced, a file never has two checks in flight (a request during a run reruns it once
// afterwards), and heavy (dirlab) runs go one at a time.

export type RunCheck = (fileName: string) => Promise<void>;

export class CheckScheduler {
	private readonly timers = new Map<string, ReturnType<typeof setTimeout>>();
	private readonly running = new Set<string>();
	private readonly again = new Set<string>();
	private heavyQueue: Promise<void> = Promise.resolve();

	constructor(
		private readonly run: RunCheck,
		private readonly isHeavy: (fileName: string) => boolean,
		private readonly delayMs = 400,
	) {}

	/** Asks for a check of fileName; returns at once. */
	request(fileName: string): void {
		const pending = this.timers.get(fileName);
		if (pending) clearTimeout(pending);
		this.timers.set(fileName, setTimeout(() => { this.timers.delete(fileName); void this.start(fileName); }, this.delayMs));
	}

	/** Forgets a closed file's pending request. */
	cancel(fileName: string): void {
		const pending = this.timers.get(fileName);
		if (pending) clearTimeout(pending);
		this.timers.delete(fileName);
		this.again.delete(fileName);
	}

	/** True while nothing is pending or running (for tests). */
	idle(): boolean {
		return this.timers.size === 0 && this.running.size === 0;
	}

	private async start(fileName: string): Promise<void> {
		if (this.running.has(fileName)) {
			this.again.add(fileName);
			return;
		}
		this.running.add(fileName);
		try {
			if (this.isHeavy(fileName)) {
				const turn = this.heavyQueue.then(() => this.run(fileName));
				this.heavyQueue = turn.catch(() => undefined);
				await turn;
			} else {
				await this.run(fileName);
			}
		} catch {
			// the runner reports its own failures
		} finally {
			this.running.delete(fileName);
			if (this.again.delete(fileName)) void this.start(fileName);
		}
	}
}
