import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const clang = "C:/Users/jojoj/AppData/Local/Android/Sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe";
const out = join(tmpdir(), "opentv_badges_test.wasm");

execFileSync(clang, [
  "--target=wasm32",
  "-O2",
  "-nostdlib",
  "-Wl,--no-entry",
  "-Wl,--export=run_badges_tests",
  "-o", out,
  "tests/badges_test.c",
], { stdio: "inherit" });

const mod = await WebAssembly.compile(readFileSync(out));
const inst = await WebAssembly.instantiate(mod);
const res = inst.exports.run_badges_tests();
if (res <= 0) {
  console.error(`badges_test FAILED: ${-res} assertions failed`);
  process.exit(1);
}
console.log(`badges_test PASSED: ${res} assertions`);
