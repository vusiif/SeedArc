// SPDX-License-Identifier: GPL-3.0-or-later
// Releases of a program kept in one SeedArc archive with history: one snapshot per release.
import { createHash, randomUUID } from 'node:crypto';
import { constants, createReadStream } from 'node:fs';
import { copyFile, lstat, mkdtemp, opendir, rm, stat, statfs } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { ToolError, exists, inside } from './guard.mjs';

const maxFiles = 200_000;
const maxNotes = 8000; // characters; notes travel as one command-line argument
const maxPlans = 20;
const maxPathArguments = 20_000; // characters; Windows allows 32,767 for the whole command line
const rebuildPrefix = 'seedarc-rebuild: ';
const controls = /[\p{Cc}\u2028\u2029\u200e\u200f\u202a-\u202e\u2066-\u2069]/u;

export async function sha256(file) {
  const hash = createHash('sha256');
  for await (const chunk of createReadStream(file)) hash.update(chunk);
  return hash.digest('hex');
}

// Every file of a folder with its content hash. Links are refused, as seedarc refuses them.
export async function manifest(folder, signal) {
  const files = new Map();
  const emptyDirs = [];
  async function walk(dir, rel) {
    let empty = true;
    for await (const entry of await opendir(dir)) {
      signal?.throwIfAborted();
      empty = false;
      const name = rel ? `${rel}/${entry.name}` : entry.name;
      const full = path.join(dir, entry.name);
      if (entry.isDirectory()) {
        await walk(full, name);
      } else if (entry.isFile()) {
        if (files.size >= maxFiles) throw new ToolError(`more than ${maxFiles} files in the folder`);
        const s = await stat(full, { bigint: true });
        files.set(name, { size: Number(s.size), mtime: s.mtimeNs, sha: await sha256(full) });
      } else {
        throw new ToolError('the folder holds a link or special file, which cannot be stored', name);
      }
    }
    if (empty && rel) emptyDirs.push(rel);
  }
  await walk(folder, '');
  return { files, emptyDirs };
}

function digest(m, { times }) {
  const hash = createHash('sha256');
  for (const [name, f] of [...m.files].sort(([a], [b]) => (a < b ? -1 : 1))) {
    hash.update(JSON.stringify([name, f.size, f.sha, times ? String(f.mtime) : '']));
  }
  hash.update(JSON.stringify([...m.emptyDirs].sort()));
  return hash.digest('hex');
}

const totalBytes = (m) => [...m.files.values()].reduce((sum, f) => sum + f.size, 0);

export function composeNote(name, notes, rebuild) {
  return [name, notes && `\n${notes}`, rebuild && `\n${rebuildPrefix}${JSON.stringify(rebuild)}`]
    .filter(Boolean)
    .join('\n');
}

// The first line is the release's name. A rebuild line counts only as the last line and only with
// exactly the expected form: the note comes from the archive and may hold anything.
export function parseNote(note = '') {
  const lines = note.split('\n');
  let rebuild = null;
  if (lines.length > 1 && lines.at(-1).startsWith(rebuildPrefix)) {
    try {
      const r = JSON.parse(lines.at(-1).slice(rebuildPrefix.length));
      if (
        (r.format === 1 || r.format === 2) &&
        /^[a-zA-Z0-9/-]{1,200}$/.test(r.recipe) &&
        /^[0-9a-f]{64}$/.test(r.sha256)
      ) {
        rebuild = { format: r.format, recipe: r.recipe, sha256: r.sha256 };
        lines.pop();
      }
    } catch {
      // not ours: shown as part of the notes
    }
  }
  return { name: lines[0], notes: lines.slice(1).join('\n').trim(), rebuild };
}

export class Releases {
  #plans = new Map();
  #writing = Promise.resolve();

  constructor(seedarc, guard, { maxExtractBytes }) {
    this.seedarc = seedarc;
    this.guard = guard;
    this.maxExtractBytes = maxExtractBytes;
  }

  // One preview, add or export at a time.
  #alone(work) {
    const result = this.#writing.then(work);
    this.#writing = result.catch(() => {});
    return result;
  }

  async #inTemp(work) {
    const dir = await mkdtemp(path.join(os.tmpdir(), 'seedarc-mcp-'));
    try {
      return await work(dir);
    } finally {
      await rm(dir, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
    }
  }

  async #versions(archive, signal) {
    const d = await this.seedarc.describe(archive, { signal });
    if (!d.history) {
      throw new ToolError('this is not an archive with history, so it has no versions');
    }
    const versions = d.generations.map((g) => ({
      index: g.index,
      ...parseNote(g.note),
      stored_at: g.added_time ? new Date(g.added_time / 1e6).toISOString() : null,
      new_or_changed_files: g.files,
      deleted_files: g.deleted_files,
      recovery: g.recovery ?? 'off',
      recipe: g.recipe,
    }));
    return { versions, bytes: d.archive_bytes, files: d.files };
  }

  // A number is the index; text is the name.
  #pick(versions, wanted) {
    if (typeof wanted === 'number') {
      if (!versions[wanted]) throw new ToolError(`no version with index ${wanted}`);
      return versions[wanted];
    }
    const found = versions.filter((v) => v.name === wanted);
    if (found.length === 1) return found[0];
    throw new ToolError(
      `${found.length === 0 ? 'no version' : 'several versions'} named ${JSON.stringify(wanted)}; ` +
        'archive_info lists them with their index',
    );
  }

  async #extract(archive, at, output, { paths = [], signal } = {}) {
    // Too many paths for a command line: everything, which holds them too.
    const chosen = paths.reduce((n, p) => n + p.length + 3, 0) <= maxPathArguments ? paths : [];
    await this.seedarc.run(
      ['extract', '--at', String(at), '-o', output, '--max-output', String(this.maxExtractBytes),
        '--', archive, ...chosen],
      { signal },
    );
  }

  // What differs between versions a and b. Entries of different generations can still hold the
  // same bytes (only the time changed, or the content came back); those are read and compared.
  async #diff(archive, a, b, signal) {
    const [from, to] = [await this.seedarc.list(archive, a, { signal }),
      await this.seedarc.list(archive, b, { signal })];
    const changes = [];
    const unsure = [];
    let same = 0;
    for (const [name, f] of to.files) {
      const old = from.files.get(name);
      if (!old) changes.push({ change: 'added', path: name, bytes: f.size });
      else if (old.generation === f.generation) same += 1;
      else if (old.size !== f.size) {
        changes.push({ change: 'changed', path: name, bytes: f.size, old_bytes: old.size });
      } else unsure.push(name);
    }
    for (const [name, f] of from.files) {
      if (!to.files.has(name)) changes.push({ change: 'removed', path: name, bytes: f.size });
    }
    let onlyTime = 0;
    if (unsure.length > 0) {
      await this.#inTemp(async (dir) => {
        const [x, y] = [path.join(dir, 'a'), path.join(dir, 'b')];
        await this.#extract(archive, a, x, { paths: unsure, signal });
        await this.#extract(archive, b, y, { paths: unsure, signal });
        for (const name of unsure) {
          const { size: bytes, modified } = to.files.get(name);
          if ((await sha256(path.join(x, name))) !== (await sha256(path.join(y, name)))) {
            changes.push({ change: 'changed', path: name, bytes, old_bytes: bytes });
          } else if (modified !== from.files.get(name).modified) {
            onlyTime += 1;
          } else {
            same += 1; // changed in between and changed back
          }
        }
      });
    }
    changes.sort((p, q) => q.bytes - p.bytes || (p.path < q.path ? -1 : 1));
    const count = (kind) => changes.filter((c) => c.change === kind).length;
    return {
      counts: {
        added: count('added'),
        removed: count('removed'),
        changed: count('changed'),
        only_time_changed: onlyTime,
        unchanged: same,
      },
      changes,
    };
  }

  async info(archive, signal) {
    const file = await this.guard.resolve(archive);
    const { versions, bytes, files } = await this.#versions(file, signal);
    return {
      result: { archive_bytes: bytes, versions: versions.length, files_in_latest: files },
      data: { versions },
    };
  }

  async compare(archive, from, to, { offset, limit }, signal) {
    const file = await this.guard.resolve(archive);
    const { versions } = await this.#versions(file, signal);
    const [a, b] = [this.#pick(versions, from), this.#pick(versions, to)];
    const { counts, changes } = await this.#diff(file, a.index, b.index, signal);
    return {
      result: { from_index: a.index, to_index: b.index, counts, ...pageInfo(changes, offset, limit) },
      data: { from: a.name, to: b.name, changes: changes.slice(offset, offset + limit) },
    };
  }

  // In which versions one file was added, changed or removed.
  async fileHistory(archive, name, signal) {
    const file = await this.guard.resolve(archive);
    const { versions } = await this.#versions(file, signal);
    const entries = [];
    for (const v of versions) {
      entries.push((await this.seedarc.list(file, v.index, { signal })).files.get(name));
    }
    if (!entries.some(Boolean)) {
      throw new ToolError('no version holds that file; give its path as the archive has it, with /');
    }
    const events = [];
    await this.#inTemp(async (dir) => {
      const hashes = new Map(); // by generation, which holds one entry for this path
      const hash = async (index) => {
        const { generation } = entries[index];
        if (!hashes.has(generation)) {
          const out = path.join(dir, String(index));
          await this.#extract(file, index, out, { paths: [name], signal });
          hashes.set(generation, await sha256(path.join(out, name)));
        }
        return hashes.get(generation);
      };
      for (const [i, now] of entries.entries()) {
        const before = entries[i - 1];
        let event = null;
        if (now && !before) event = 'added';
        else if (!now && before) event = 'removed';
        else if (now && now.generation !== before.generation) {
          const changed = now.size !== before.size || (await hash(i)) !== (await hash(i - 1));
          event = changed ? 'changed' : 'only_time_changed';
        }
        if (event) {
          events.push({ index: i, version: versions[i].name, event, bytes: now?.size, modified: now?.modified });
        }
      }
    });
    return { result: { versions: versions.length, events: events.length }, data: { path: name, events } };
  }

  async verify(archive, signal) {
    const file = await this.guard.resolve(archive);
    const r = await this.seedarc.run(['verify', '--', file], { signal, okCodes: [0, 1] });
    return { result: { intact: r.code === 0 }, data: { seedarc_message: (r.stdout + r.stderr).trim() } };
  }

  // The archive to add to: { file, sha (null: to be created), names }.
  async #target(archive, signal) {
    const file = await this.guard.resolve(archive, { mustExist: false });
    if (!/\.sarc$/i.test(file)) throw new ToolError('the archive name must end in .sarc');
    if (/\.part\d+\.sarc$/i.test(file) || (await exists(file.replace(/\.sarc$/i, '.part001.sarc')))) {
      throw new ToolError('archives in volumes are not supported by this server');
    }
    if (await exists(`${file}.seedarc-append`)) {
      throw new ToolError('an earlier change to this archive was interrupted; run "seedarc recover" on it first');
    }
    if (!(await exists(file))) return { file, sha: null, names: [] };
    const { versions } = await this.#versions(file, signal);
    return { file, sha: await sha256(file), names: versions.map((v) => v.name) };
  }

  #checkText(version, names) {
    const { name, notes = '' } = version;
    if (name.trim() !== name || name === '' || name.length > 200 || name.startsWith('-') || controls.test(name)) {
      throw new ToolError('a version name is one line of 1 to 200 characters that does not begin with "-"');
    }
    if (names.includes(name)) {
      throw new ToolError(`the archive already has a version named ${JSON.stringify(name)}`);
    }
    if (notes.length > maxNotes || notes.includes('\0')) {
      throw new ToolError(`notes are at most ${maxNotes} characters`);
    }
    if (notes.split('\n').some((l) => l.startsWith(rebuildPrefix))) {
      throw new ToolError(`no line of the notes may begin with "${rebuildPrefix.trim()}"`);
    }
  }

  // Whether packing the folder gives the published .sarc again, byte for byte.
  async #rebuildable(folder, published, dir, signal) {
    const d = await this.seedarc.describe(published, { signal });
    if (d.history || d.generations.length !== 1) return null;
    const again = path.join(dir, `rebuild-${randomUUID()}.sarc`);
    await this.#pack(folder, again, d.format_version, d.recipe, signal);
    const [want, got] = [await sha256(published), await sha256(again)];
    await rm(again);
    return want === got ? { format: d.format_version, recipe: d.recipe, sha256: want } : null;
  }

  #pack(folder, output, format, recipe, signal) {
    return this.seedarc.run(
      ['compress', '--format', format === 1 ? 'sarc' : 'sarc2', ...(recipe ? ['--recipe', recipe] : []),
        '-o', output, '--', folder],
      { signal },
    );
  }

  // Always compares contents: releases often carry one fixed file time, and a changed file of the
  // same size and time would otherwise be taken for unchanged (ADR-0035 5.1).
  async #snapshot(archive, version, createArgs, signal) {
    const before = (await exists(archive)) ? (await this.seedarc.describe(archive)).generations.length : 0;
    await this.seedarc.run(
      ['snapshot', '--check-content', '--note', version.note, ...(before === 0 ? createArgs : []),
        '--', archive, version.folder],
      { signal },
    );
    const after = await this.seedarc.describe(archive);
    return after.generations.length > before ? { index: before, bytes: after.archive_bytes } : null;
  }

  async #holds(archive, index, want, signal) {
    return this.#inTemp(async (dir) => {
      const out = path.join(dir, 'out');
      await this.#extract(archive, index, out, { signal });
      return digest(await manifest(out, signal), { times: false }) === want;
    });
  }

  preview(request, signal) {
    return this.#alone(() => this.#inTemp((dir) => this.#preview(request, dir, signal)));
  }

  async #preview({ archive, versions, create = {} }, dir, signal) {
    const target = await this.#target(archive, signal);
    const createArgs = [];
    if (target.sha === null) {
      if (create.tier && create.recipe) throw new ToolError('give a tier or a recipe, not both');
      if (create.recipe) createArgs.push('--recipe', create.recipe);
      else createArgs.push('--tier', create.tier ?? 'medium');
      createArgs.push('--recovery', create.recovery ?? '5%');
      if (create.block) createArgs.push('--block', create.block);
    } else if (Object.values(create).some((v) => v !== undefined)) {
      throw new ToolError('the settings in "create" apply only to a new archive; this one exists');
    }

    const plan = { archive: target.file, sha: target.sha, createArgs, versions: [] };
    const names = [...target.names];
    let bytes = 0;
    for (const v of versions) {
      this.#checkText(v, names);
      names.push(v.name);
      const folder = await this.guard.resolve(v.folder);
      if (!(await lstat(folder)).isDirectory()) {
        throw new ToolError(`not a folder: ${JSON.stringify(v.folder)}`);
      }
      if (inside(folder, target.file)) throw new ToolError('the archive must not lie inside a folder it stores');
      const published = v.published_sarc && (await this.guard.resolve(v.published_sarc));
      const m = await manifest(folder, signal);
      if (m.files.size === 0) throw new ToolError(`no files in ${JSON.stringify(v.folder)}`);
      bytes += totalBytes(m);
      plan.versions.push({ ...v, folder, published, files: m.files.size,
        state: digest(m, { times: true }), content: digest(m, { times: false }) });
    }
    const { bavail, bsize } = await statfs(dir);
    const need = bytes * 2 + (target.sha ? (await stat(target.file)).size : 0);
    if (bavail * bsize < need) {
      throw new ToolError(`the preview needs up to ${need} bytes free in the temporary folder`);
    }

    // A real run on a copy: exact numbers, and proof that every version comes out as it went in.
    const copy = path.join(dir, 'preview.sarc');
    if (target.sha) await copyFile(target.file, copy);
    let size = target.sha ? (await stat(copy)).size : 0;
    let last = target.names.length - 1;
    const result = [];
    const data = [];
    for (const v of plan.versions) {
      const rebuild = v.published ? await this.#rebuildable(v.folder, v.published, dir, signal) : null;
      v.note = composeNote(v.name, v.notes, rebuild);
      const stored = await this.#snapshot(copy, v, createArgs, signal);
      const row = { files: v.files, will_be_stored: stored !== null };
      if (v.published) row.published_sarc_can_be_rebuilt = rebuild !== null;
      if (stored) {
        if (!(await this.#holds(copy, stored.index, v.content, signal))) {
          throw new ToolError('the preview does not give back the same files; nothing was stored. Please report this');
        }
        row.index = stored.index;
        row.archive_grows_by = stored.bytes - size;
        const shown = { name: v.name, notes: v.notes ?? '' };
        if (last >= 0) {
          const { counts, changes } = await this.#diff(copy, last, stored.index, signal);
          row.compared_with_index = last;
          row.counts = counts;
          const removed = changes.filter((c) => c.change === 'removed');
          Object.assign(row, { changes_shown: Math.min(changes.length, 50), removed_shown: Math.min(removed.length, 50) });
          Object.assign(shown, { largest_changes: changes.slice(0, 50), removed: removed.slice(0, 50).map((c) => c.path) });
        }
        data.push(shown);
        size = stored.bytes;
        last = stored.index;
      } else {
        row.why = 'same files as the version before it; the archive keeps no second copy and no name for it';
        data.push({ name: v.name });
      }
      result.push(row);
    }
    if (!result.some((r) => r.will_be_stored)) {
      return { result: { nothing_to_store: true, versions: result }, data: { versions: data } };
    }
    const id = randomUUID();
    this.#plans.set(id, plan);
    if (this.#plans.size > maxPlans) this.#plans.delete(this.#plans.keys().next().value);
    return {
      result: { preview_id: id, creates_archive: target.sha === null, archive_bytes_after: size, versions: result,
        next: 'Show this to the user. Call add_version with preview_id only after they agree.' },
      data: { versions: data },
    };
  }

  // No signal: once it writes to the user's archive it runs to the end.
  add(id) {
    return this.#alone(async () => {
      const plan = this.#plans.get(id);
      if (!plan) throw new ToolError('no such preview (they are kept only while this server runs); preview again');
      const target = await this.#target(plan.archive);
      if (target.file !== plan.archive || target.sha !== plan.sha) {
        throw new ToolError('the archive changed after the preview; preview again');
      }
      for (const v of plan.versions) {
        if (digest(await manifest(await this.guard.resolve(v.folder)), { times: true }) !== v.state) {
          throw new ToolError(`${JSON.stringify(v.folder)} changed after the preview; preview again`);
        }
      }
      this.#plans.delete(id); // from here on it is used up, whatever happens
      const rows = [];
      try {
        for (const v of plan.versions) {
          const stored = await this.#snapshot(plan.archive, v, plan.createArgs);
          rows.push({ stored: stored !== null, index: stored?.index });
        }
        await this.seedarc.run(['verify', '--', plan.archive]);
        for (const [i, v] of plan.versions.entries()) {
          if (rows[i].stored && !(await this.#holds(plan.archive, rows[i].index, v.content))) {
            throw new ToolError(`version ${rows[i].index} does not give back the files that were stored`);
          }
        }
      } catch (e) {
        const done = rows.filter((r) => r.stored).length;
        throw new ToolError(
          `${e.message}. ${done} of ${plan.versions.length} versions had been written; ` +
            'look with archive_info and verify_archive before going on',
          e.detail,
        );
      }
      return {
        result: { versions: rows, archive_bytes: (await stat(plan.archive)).size,
          checked: 'whole archive verified; every new version extracted and compared with its folder',
          reminder: 'History archives use the experimental format version 2. Keep the original releases as well.' },
        data: { names: plan.versions.map((v) => v.name) },
      };
    });
  }

  export(archive, wanted, output, signal) {
    return this.#alone(async () => {
      const file = await this.guard.resolve(archive);
      const out = await this.guard.resolve(output, { mustExist: false });
      if (await exists(out)) throw new ToolError('the output exists already; nothing is overwritten');
      const { versions } = await this.#versions(file, signal);
      const v = this.#pick(versions, wanted);
      const data = { name: v.name };
      if (!/\.sarc$/i.test(out)) {
        await this.#extract(file, v.index, out, { signal });
        return { result: { index: v.index, kind: 'folder' }, data };
      }
      return this.#inTemp(async (dir) => {
        const [tree, packed] = [path.join(dir, 'tree'), path.join(dir, 'packed.sarc')];
        await this.#extract(file, v.index, tree, { signal });
        await this.#pack(tree, packed, v.rebuild?.format ?? 1, v.rebuild?.recipe, signal);
        const sha = await sha256(packed);
        if (v.rebuild && sha !== v.rebuild.sha256) {
          throw new ToolError('the archive came out different from the published one; nothing was written');
        }
        await copyFile(packed, out, constants.COPYFILE_EXCL);
        return {
          result: { index: v.index, kind: 'sarc', sha256: sha, same_as_published: v.rebuild ? true : 'not recorded' },
          data,
        };
      });
    });
  }
}

const pageInfo = (all, offset, limit) => ({
  total_changes: all.length,
  offset,
  more: offset + limit < all.length,
});
