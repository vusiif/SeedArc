// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the seedarc program and reads what it prints.
import { spawn } from 'node:child_process';
import { ToolError } from './guard.mjs';

export class SeedArc {
  constructor(exe) {
    this.exe = exe;
  }

  // Arguments go as an array, never through a shell; callers put operands after "--". There is no
  // terminal, so a command that needs a password fails instead of waiting for one.
  // Cancelling ends only commands that do not write to the user's files (`signal`).
  run(args, { signal, okCodes = [0] } = {}) {
    return new Promise((resolve, reject) => {
      const child = spawn(this.exe, args, {
        windowsHide: true,
        stdio: ['ignore', 'pipe', 'pipe'],
        signal,
      });
      const out = [];
      const err = [];
      child.stdout.on('data', (d) => out.push(d));
      child.stderr.on('data', (d) => err.push(d));
      child.on('error', (e) =>
        reject(new ToolError(e.name === 'AbortError' ? 'cancelled' : `cannot run seedarc: ${e.message}`)),
      );
      child.on('close', (code) => {
        const stdout = Buffer.concat(out).toString('utf8');
        const stderr = Buffer.concat(err).toString('utf8').trim();
        if (okCodes.includes(code)) {
          resolve({ code, stdout, stderr });
        } else if (/a password is needed/.test(stderr)) {
          reject(new ToolError('the archive is encrypted; this server does not handle passwords'));
        } else {
          reject(new ToolError(`seedarc ${args[0]} failed (exit code ${code})`, stderr));
        }
      });
    });
  }

  async describe(archive, opts) {
    return JSON.parse((await this.run(['describe', '--', archive], opts)).stdout);
  }

  // The files and empty directories of version `at` (null: the latest).
  async list(archive, at, opts) {
    const where = at === null ? [] : ['--at', String(at)];
    const { stdout } = await this.run(['list', ...where, '--', archive], opts);
    const lines = stdout.split(/\r?\n/).slice(1);
    while (lines.at(-1) === '') lines.pop();
    lines.pop(); // the totals
    const files = new Map();
    const emptyDirs = [];
    for (const line of lines) {
      const cells = line.split('\t');
      if (cells.length !== 7) throw new ToolError('seedarc list printed a line this server cannot read');
      const [size, modified, generation, , , , name] = cells;
      if (size === '-') {
        emptyDirs.push(name.slice(0, -1));
      } else {
        // Within one generation a path has one entry, so equal generations mean the same entry.
        files.set(name, { size: Number(size), modified, generation: Number.parseInt(generation, 10) });
      }
    }
    return { files, emptyDirs };
  }
}
