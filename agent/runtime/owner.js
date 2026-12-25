// Who a session belongs to: the long-lived process whose exit should close it. Agents forget
// close(), and an agent that is killed or crashes never gets to call it, so the daemon watches
// this process instead and closes the session once it is gone.
//
// The CLI itself is no owner: every `parallel-browser nodejs` is a fresh process that exits in
// seconds while the session is meant to outlive it. The owner is whatever ran the shell that ran
// the CLI — the agent, in practice (Claude Code: node → zsh → claude).
import { execFileSync } from 'node:child_process';
import { basename } from 'node:path';

// Where a person types. A shell sitting directly under one of these was started by a human in a
// terminal, not by an agent, and nothing should close their session when the terminal app quits.
const TERMINAL_HOSTS = /^(-?(login|sshd|tmux.*|screen|launchd|init|systemd)|Terminal|iTerm2|thuminald|ghostty|kitty|alacritty|wezterm-gui|xterm|gnome-terminal.*|konsole|(Code|Cursor) Helper.*)$/i;

/**
 * A pid, or null when `v` names none. Throws on garbage. There is no "leave it unwatched" any
 * more: `false` / `none` / `off` (what keepOpen() and pbpage's keep=True used to pass) say nothing,
 * so the next rule picks the owner.
 */
export function parseOwner(v, what = 'owner') {
  if (v === undefined || v === null || v === '' || v === false || /^(false|none|0|off)$/i.test(String(v))) return null;
  const pid = Number(v);
  if (!Number.isInteger(pid) || pid <= 1) throw new Error(`${what} must be a process id (an integer > 1), got ${JSON.stringify(v)}`);
  return pid;
}

/**
 * The owner to register for a session, most specific first:
 *   1. `explicit`             session(label, { owner }) — a pid
 *   2. PB_OWNER_PID           set by whatever spawns the CLI (pbpage.py sets its own pid)
 *   3. CLAUDE_PID             Claude Code puts its own pid in every shell it runs (skipped when that process is gone)
 *   4. the shell's parent     any other agent that runs commands through a shell
 * null when none applies (run by hand in a terminal, or no `ps` on this platform): unwatched,
 * exactly as before owners existed.
 */
export function resolveOwner(explicit, env = process.env) {
  const fromOpt = parseOwner(explicit);
  if (fromOpt !== null) return fromOpt;
  const fromEnv = parseOwner(env.PB_OWNER_PID, 'PB_OWNER_PID');
  if (fromEnv !== null) return fromEnv;
  // CLAUDE_PID is inherited, so a server started from a Claude session keeps the pid long after
  // that session ended, and every session it opened was "orphaned" the moment it was made.
  // A dead one names nobody.
  const claude = parseOwner(env.CLAUDE_PID, 'CLAUDE_PID');
  if (claude !== null && isAlive(claude)) return claude;
  return shellParent();
}

function shellParent() {
  if (process.platform === 'win32') return null;
  try {
    const ps = (pid, field) => execFileSync('ps', ['-o', `${field}=`, '-p', String(pid)], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], timeout: 2000 }).trim();
    const pid = Number(ps(process.ppid, 'ppid'));
    if (!Number.isInteger(pid) || pid <= 1) return null;
    if (TERMINAL_HOSTS.test(basename(ps(pid, 'comm')))) return null;
    return pid;
  } catch { return null; }
}

/** Alive unless the OS says there is no such process. EPERM (a sandbox, another user) counts as alive: guessing wrong must never close a session. */
export function isAlive(pid) {
  try { process.kill(pid, 0); return true; } catch (e) { return e.code === 'EPERM'; }
}
