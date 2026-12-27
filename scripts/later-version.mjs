#!/usr/bin/env node
// Turns a finished program into a later version by changing the number in it,
// for trying the update: 0.6.0 becomes 9.6.0. Prints the number.
//   scripts/later-version.mjs <program>
import fs from 'node:fs';
const [file] = process.argv.slice(2);
const now = fs.readFileSync(new URL('../VERSION', import.meta.url), 'utf8').trim();
const later = '9' + now.slice(1);
const program = fs.readFileSync(file);
const words = 'thuthi-browser version ';
const at = program.indexOf(words + now);
if (at < 0 || program.indexOf(words + now, at + 1) >= 0) throw new Error(`${file} does not say ${now} once`);
program.write(later, at + words.length);
fs.writeFileSync(file, program);
console.log(later);
