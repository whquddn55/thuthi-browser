import { chromium } from 'playwright-core';
const browser = await chromium.connectOverCDP('http://127.0.0.1:9222');
const ctx = browser.contexts()[0];
const page = ctx.pages()[0];
console.log('url:', page.url(), 'title:', await page.title());
try { console.log('eval:', await Promise.race([page.evaluate(() => ({t: document.title, h: document.querySelector('h1')?.textContent, html: document.documentElement.outerHTML.slice(0,120)})), new Promise((_,rej)=>setTimeout(()=>rej(new Error('eval timeout 5s')),5000))])); } catch(e) { console.log('eval error:', e.message); }
try { const p2 = await Promise.race([ctx.newPage(), new Promise((_,rej)=>setTimeout(()=>rej(new Error('newPage timeout 5s')),5000))]); console.log('newPage ok', p2.url()); await p2.goto('https://example.org', {waitUntil:'domcontentloaded', timeout: 8000}); console.log('p2 title:', await p2.title()); console.log('p2 eval:', await p2.evaluate(()=>document.title)); } catch(e) { console.log('newPage/goto error:', e.message); }
await browser.close();
