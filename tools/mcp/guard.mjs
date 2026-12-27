// SPDX-License-Identifier: GPL-3.0-or-later
// Where the server may read and write: only below the folders named with --root.
import { realpath, lstat } from 'node:fs/promises';
import path from 'node:path';

// An error whose text is meant for the caller. `detail` is text from seedarc, which can quote
// names from an archive, so it is reported apart from the message.
export class ToolError extends Error {
  constructor(message, detail) {
    super(message);
    this.detail = detail;
  }
}

export async function exists(p) {
  try {
    await lstat(p);
    return true;
  } catch (e) {
    if (e.code === 'ENOENT' || e.code === 'ENOTDIR') return false;
    throw e;
  }
}

export function inside(root, p) {
  const rel = path.relative(root, p);
  return rel === '' || (rel !== '..' && !rel.startsWith(`..${path.sep}`) && !path.isAbsolute(rel));
}

export class Guard {
  constructor(roots) {
    this.roots = roots;
  }

  static async create(roots) {
    if (roots.length === 0) throw new Error('give at least one --root <folder>');
    return new Guard(await Promise.all(roots.map((r) => realpath(r))));
  }

  // The real path of `p`, links resolved. What does not exist yet must have an existing parent.
  async resolve(p, { mustExist = true } = {}) {
    if (!path.isAbsolute(p)) throw new ToolError(`give an absolute path, not ${JSON.stringify(p)}`);
    const full = path.resolve(p);
    if (process.platform === 'win32') {
      const rest = full.slice(path.parse(full).root.length);
      // Alternate data streams, and names Windows would silently change.
      if (rest.includes(':') || rest.split(path.sep).some((s) => /[. ]$/.test(s))) {
        throw new ToolError(`not a usable path: ${JSON.stringify(p)}`);
      }
    }
    let real;
    if (await exists(full)) {
      real = await realpath(full);
    } else {
      if (mustExist) throw new ToolError(`not found: ${JSON.stringify(p)}`);
      const parent = path.dirname(full);
      if (!(await exists(parent))) {
        throw new ToolError(`its folder does not exist: ${JSON.stringify(p)}`);
      }
      real = path.join(await realpath(parent), path.basename(full));
    }
    if (!this.roots.some((r) => inside(r, real))) {
      throw new ToolError(`outside the folders this server may use: ${JSON.stringify(p)}`);
    }
    return real;
  }
}
