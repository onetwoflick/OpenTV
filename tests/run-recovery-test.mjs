import fs from 'node:fs';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(__dirname, '..');
const clang = 'C:\\Users\\jojoj\\AppData\\Local\\Android\\Sdk\\ndk\\27.0.12077973\\toolchains\\llvm\\prebuilt\\windows-x86_64\\bin\\clang.exe';
const outWasm = path.join(__dirname, 'stream_recovery_test.wasm');

execFileSync(clang, [
  '--target=wasm32',
  '-nostdlib',
  '-O2',
  '-DOPENTV_RECOVERY_FREESTANDING',
  '-I', path.join(root, 'src'),
  '-Wl,--no-entry',
  '-Wl,--export=run_recovery_tests',
  '-o', outWasm,
  path.join(__dirname, 'stream_recovery_test.c'),
], { stdio: 'inherit' });

const bytes = fs.readFileSync(outWasm);
fs.unlinkSync(outWasm);
const { instance } = await WebAssembly.instantiate(bytes);
const code = instance.exports.run_recovery_tests();
if (code !== 0) {
  console.error(`FAIL: stream recovery test assertion #${code}`);
  process.exit(1);
}
console.log('PASS: all 44 stream recovery assertions succeeded');
