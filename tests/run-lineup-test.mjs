import fs from 'node:fs';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(__dirname, '..');
const clang = 'C:\\Users\\jojoj\\AppData\\Local\\Android\\Sdk\\ndk\\27.0.12077973\\toolchains\\llvm\\prebuilt\\windows-x86_64\\bin\\clang.exe';
const outWasm = path.join(__dirname, 'lineup_test.wasm');

execFileSync(clang, [
  '--target=wasm32',
  '-nostdlib',
  '-O2',
  '-DOPENTV_LINEUP_FREESTANDING',
  '-I', path.join(root, 'src'),
  '-Wl,--no-entry',
  '-Wl,--export=run_lineup_tests',
  '-Wl,--initial-memory=67108864',
  '-o', outWasm,
  path.join(__dirname, 'lineup_test.c'),
], { stdio: 'inherit' });

const bytes = fs.readFileSync(outWasm);
fs.unlinkSync(outWasm);
const { instance } = await WebAssembly.instantiate(bytes);
const code = instance.exports.run_lineup_tests();
if (code !== 0) {
  console.error(`FAIL: lineup test assertion #${code}`);
  process.exit(1);
}
console.log('PASS: all lineup tests succeeded (511, 513, 1500, 3000, 3200, wrap, backups, filters, <10% RAM)');
