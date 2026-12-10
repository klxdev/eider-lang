// usage: node tables.mjs <dir with tables.js and tables.wasm>
import { readFileSync } from 'fs';
const dir = process.argv[2];
const { load } = await import(dir + '/tables.js');
const m = await load(readFileSync(dir + '/tables.wasm'));
console.log(m.sum(), m.at(0n), m.at(5n), m.find(2n), m.find(77n), m.find(3n));
console.log(m.shapes(), m.wide(), m.grown(), m.inner());
// twice: the first calls changed nothing
console.log(m.sum(), m.shapes(), m.grown(), m.inner());
try { m.at(6n); console.log('no trap'); } catch (e) { console.log('trap'); }
