#!/usr/bin/env node
// CLI for the thuthi-browser local control socket (no TCP ports).
//   scripts/thuthi-browser.mjs tabs
//   scripts/thuthi-browser.mjs group create --title "작업" --color blue --tab 1
import http from 'node:http';

const uid = typeof process.getuid === 'function' ? process.getuid() : 0;
const SOCKET =
  process.env.THUTHI_CONTROL_SOCKET ||
  process.env.CB_CONTROL_SOCKET ||
  (process.platform === 'win32'
    ? '\\\\.\\pipe\\thuthi-browser-control'
    : `/tmp/thuthi-browser-control-${uid}`);

function request(method, path, body) {
  return new Promise((resolve, reject) => {
    const payload = body === undefined ? '' : JSON.stringify(body);
    const req = http.request(
      {
        socketPath: SOCKET,
        path,
        method,
        headers: {
          'Content-Type': 'application/json',
          'Content-Length': Buffer.byteLength(payload),
        },
      },
      (res) => {
        let data = '';
        res.setEncoding('utf8');
        res.on('data', (chunk) => { data += chunk; });
        res.on('end', () => {
          try {
            resolve(JSON.parse(data));
          } catch {
            reject(new Error(`invalid response: ${data}`));
          }
        });
      },
    );
    req.on('error', (e) => reject(new Error(`cannot reach ${SOCKET}: ${e.message}`)));
    if (payload) req.write(payload);
    req.end();
  });
}

function usage() {
  console.log(`usage: thuthi-browser <command>

  tabs [--json]                              list tabs
  open <url>                                 open a new tab
  activate <tabId>                           activate a tab
  close <tabId>                              close a tab
  move <tabId> <index>                       move a tab to a 0-based index
  navigate <url>                             navigate the active tab
  groups [--json]                            list tab groups
  group create [--title T] [--color C] [--tab ID]... [--tabs 1,2]
  group update <groupId> [--title T] [--color C] [--collapsed on|off]
  group collapse <groupId> [on|off]
  group close <groupId>                      close all tabs in the group
  group ungroup <groupId>                    ungroup without closing tabs
  group tab <tabId> <groupId|none>           assign / unassign one tab
  layout [top|left]                          show or set tab strip position

colors: blue red yellow green pink purple cyan orange grey or #rrggbb`);
}

function parseFlags(args) {
  const flags = {};
  const rest = [];
  for (let i = 0; i < args.length; i++) {
    const a = args[i];
    if (a.startsWith('--')) {
      const key = a.slice(2);
      if (key === 'json') { flags.json = true; continue; }
      const value = args[i + 1];
      if (value === undefined) throw new Error(`missing value for --${key}`);
      if (key === 'tab') (flags.tab ??= []).push(Number(value));
      else if (key === 'tabs') flags.tabs = value.split(',').map(Number);
      else flags[key] = value;
      i++;
    } else {
      rest.push(a);
    }
  }
  return { flags, rest };
}

function printGroups(out) {
  for (const g of out.groups || []) {
    const state = g.collapsed ? 'collapsed' : 'expanded';
    console.log(`${g.id} [${g.color}] ${g.title} (${state}) tabs: ${(g.tabIds || []).join(', ') || '-'}`);
  }
}

function parseBool(v) {
  if (v === 'on' || v === 'true' || v === '1') return true;
  if (v === 'off' || v === 'false' || v === '0') return false;
  throw new Error(`expected on|off, got "${v}"`);
}

async function main() {
  const argv = process.argv.slice(2);
  if (!argv.length || argv[0] === '--help' || argv[0] === '-h') {
    usage();
    return;
  }
  const { flags, rest } = parseFlags(argv);
  const cmd = rest[0];
  let out;

  if (cmd === 'tabs') {
    out = await request('GET', '/tabs');
    if (!flags.json) {
      for (const t of out.tabs || []) {
        const mark = t.active ? '*' : ' ';
        const grp = t.groupId ? ` [group ${t.groupId}]` : '';
        const status = t.loading ? ' (loading)' : '';
        console.log(`${mark} ${t.id}${grp}${status} ${t.title || t.url} — ${t.url}`);
      }
      return;
    }
  } else if (cmd === 'open') {
    if (!rest[1]) throw new Error('usage: open <url>');
    out = await request('POST', '/tabs', { url: rest[1] });
  } else if (cmd === 'activate') {
    if (!rest[1]) throw new Error('usage: activate <tabId>');
    out = await request('POST', '/tabs/activate', { id: Number(rest[1]) });
  } else if (cmd === 'close') {
    if (!rest[1]) throw new Error('usage: close <tabId>');
    out = await request('POST', '/tabs/close', { id: Number(rest[1]) });
  } else if (cmd === 'move') {
    if (!rest[1] || rest[2] === undefined) throw new Error('usage: move <tabId> <index>');
    out = await request('POST', '/tabs/move', { id: Number(rest[1]), index: Number(rest[2]) });
  } else if (cmd === 'navigate') {
    if (!rest[1]) throw new Error('usage: navigate <url>');
    out = await request('POST', '/navigate', { url: rest[1] });
  } else if (cmd === 'layout' || cmd === 'tabs-position') {
    if (!rest[1]) {
      const res = await request('GET', '/settings');
      if (flags.json) console.log(JSON.stringify(res));
      else console.log(res.settings?.tabsPosition || 'top');
      return;
    }
    out = await request('POST', '/settings/tabs-position', { position: rest[1] });
  } else if (cmd === 'groups') {
    out = await request('GET', '/groups');
    if (!flags.json) {
      printGroups(out);
      return;
    }
  } else if (cmd === 'group') {
    const sub = rest[1];
    if (sub === 'create') {
      const tabIds = [...(flags.tab || []), ...(flags.tabs || [])];
      const body = { tabIds };
      if (flags.title !== undefined) body.title = flags.title;
      if (flags.color !== undefined) body.color = flags.color;
      out = await request('POST', '/groups', body);
    } else if (sub === 'update') {
      const id = Number(rest[2]);
      if (!Number.isFinite(id)) throw new Error('usage: group update <groupId> [...]');
      const body = { id };
      if (flags.title !== undefined) body.title = flags.title;
      if (flags.color !== undefined) body.color = flags.color;
      if (flags.collapsed !== undefined) body.collapsed = parseBool(flags.collapsed);
      out = await request('POST', '/groups/update', body);
    } else if (sub === 'collapse') {
      const id = Number(rest[2]);
      if (!Number.isFinite(id)) throw new Error('usage: group collapse <groupId> [on|off]');
      const collapsed = rest[3] === undefined ? true : parseBool(rest[3]);
      out = await request('POST', '/groups/update', { id, collapsed });
    } else if (sub === 'close') {
      const id = Number(rest[2]);
      if (!Number.isFinite(id)) throw new Error('usage: group close <groupId>');
      out = await request('POST', '/groups/close', { id });
    } else if (sub === 'ungroup') {
      const id = Number(rest[2]);
      if (!Number.isFinite(id)) throw new Error('usage: group ungroup <groupId>');
      out = await request('POST', '/groups/ungroup', { id });
    } else if (sub === 'tab') {
      const id = Number(rest[2]);
      if (!Number.isFinite(id) || rest[3] === undefined) throw new Error('usage: group tab <tabId> <groupId|none>');
      const groupId = rest[3] === 'none' || rest[3] === '0' ? 0 : Number(rest[3]);
      if (!Number.isFinite(groupId)) throw new Error(`invalid group id: ${rest[3]}`);
      out = await request('POST', '/tabs/group', { id, groupId });
    } else if (sub === 'list' || sub === undefined) {
      out = await request('GET', '/groups');
    } else {
      throw new Error(`unknown group subcommand: ${sub}`);
    }
  } else {
    throw new Error(`unknown command: ${cmd}`);
  }

  if (out && out.ok === false) {
    throw new Error(out.error || 'request failed');
  }
  if (out && out.groups && !flags.json) {
    printGroups(out);
    return;
  }
  if (flags.json) {
    console.log(JSON.stringify(out));
    return;
  }
  if (cmd === 'open') console.log(`opened tab ${out.id}`);
  else if (cmd === 'group' && rest[1] === 'create') console.log(`created group ${out.id}`);
  else console.log('ok');
}

main().catch((e) => {
  console.error(`thuthi-browser: ${e.message}`);
  process.exit(1);
});
