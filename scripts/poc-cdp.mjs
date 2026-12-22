import { chromium } from 'playwright-core';

const uid = typeof process.getuid === 'function' ? process.getuid() : 0;
const cdpSock = process.platform === 'win32'
  ? '\\\\.\\pipe\\thuthi-browser-cdp'
  : `/tmp/thuthi-browser-cdp-${uid}`;
const endpoint =
  process.env.CDP_URL || `ws+unix://${cdpSock}:/devtools/browser`;
const browser = await chromium.connectOverCDP(endpoint);
console.log('connected. contexts:', browser.contexts().length);
const ctx = browser.contexts()[0];
console.log('pages in default context:', ctx.pages().map(p => p.url()));
const page = ctx.pages()[0] ?? await ctx.newPage();
console.log('page title:', await page.title());
console.log('page eval:', await page.evaluate(() => document.title));

const p2 = await ctx.newPage();
await p2.goto('https://example.org', { waitUntil: 'domcontentloaded', timeout: 15000 });
console.log('new tab title:', await p2.title(), 'eval:', await p2.evaluate(() => document.title));
console.log('new tab count:', ctx.pages().length);
await p2.close();
console.log('after close count:', ctx.pages().length);
console.log('done');
await browser.close();
