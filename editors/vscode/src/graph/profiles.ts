// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

// Finds dialect profiles in installed extensions (`contributes.nodelangDialects`). Reads package.json data only: the
// dialect extension is never activated for this.
import { readFileSync } from 'node:fs';
import * as path from 'node:path';
import { DialectSchema, parseSchema } from '../schema';
import { DialectProfile, parseProfile } from './profile';

export interface ExtensionLike {
	id: string;
	extensionPath: string;
	packageJSON: { contributes?: { nodelangDialects?: unknown } };
}

export interface ProfileScan {
	profiles: Map<string, DialectProfile>;
	/** Completion and hover data (`schema`, optional per entry). */
	schemas: Map<string, DialectSchema>;
	/** One message per broken contribution; the viewer shows them once and falls back to the generic view. */
	problems: string[];
}

export function scanProfiles(extensions: readonly ExtensionLike[], read = (file: string) => readFileSync(file, 'utf8')): ProfileScan {
	const profiles = new Map<string, DialectProfile>();
	const schemas = new Map<string, DialectSchema>();
	const problems: string[] = [];
	for (const extension of extensions) {
		const contributed = extension.packageJSON.contributes?.nodelangDialects;
		if (contributed === undefined) continue;
		if (!Array.isArray(contributed)) {
			problems.push(`${extension.id}: contributes.nodelangDialects must be a list`);
			continue;
		}
		for (const entry of contributed as { id?: unknown; profile?: unknown; schema?: unknown }[]) {
			if (typeof entry?.id !== 'string' || typeof entry?.profile !== 'string') {
				problems.push(`${extension.id}: each nodelangDialects entry needs "id" and "profile"`);
				continue;
			}
			const file = path.join(extension.extensionPath, entry.profile);
			try {
				const profile = parseProfile(JSON.parse(read(file)), `${extension.id} ${entry.profile}`);
				if (profile.id !== entry.id) throw new Error(`${extension.id} ${entry.profile}: id "${profile.id}" differs from the contribution's "${entry.id}"`);
				if (profiles.has(profile.id)) throw new Error(`${extension.id}: dialect "${profile.id}" already has a profile`);
				profiles.set(profile.id, profile);
			} catch (error) {
				problems.push(error instanceof Error ? error.message : String(error));
			}
			if (entry.schema === undefined) continue;
			try {
				if (typeof entry.schema !== 'string') throw new Error(`${extension.id}: "schema" must be a path`);
				const schema = parseSchema(JSON.parse(read(path.join(extension.extensionPath, entry.schema))), `${extension.id} ${entry.schema}`);
				if (schema.dialect !== entry.id) throw new Error(`${extension.id} ${entry.schema}: dialect "${schema.dialect}" differs from the contribution's "${entry.id}"`);
				schemas.set(schema.dialect, schema);
			} catch (error) {
				problems.push(error instanceof Error ? error.message : String(error));
			}
		}
	}
	return { profiles, schemas, problems };
}
