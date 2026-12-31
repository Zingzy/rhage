import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const dir = path.dirname(fileURLToPath(import.meta.url));
const wasmPath = path.join(dir, "dist", "rhage-fec.wasm");
const wasmBytes = fs.readFileSync(wasmPath);

const mod = new WebAssembly.Module(wasmBytes);
const imports = WebAssembly.Module.imports(mod);
const exportsList = WebAssembly.Module.exports(mod).map((e) => e.name);

console.log(`wasm_bytes=${wasmBytes.byteLength}`);
console.log(`imports=${JSON.stringify(imports)}`);
console.log(`exports=${JSON.stringify(exportsList)}`);

assert.equal(imports.length, 0, "expected 0 WASM imports");
assert.ok(exportsList.includes("memory"), "expected exported memory");
assert.ok(exportsList.includes("blood_alloc"), "expected exported blood_alloc");
assert.ok(exportsList.includes("blood_free"), "expected exported blood_free");
assert.ok(exportsList.includes("pulse_cauchy_encode_parity"), "expected pulse_cauchy_encode_parity");
assert.ok(exportsList.includes("pulse_cauchy_recover"), "expected pulse_cauchy_recover");

const instance = await WebAssembly.instantiate(mod, {});
const ex = instance.exports;
if (typeof ex.__wasm_call_ctors === "function") {
  ex.__wasm_call_ctors();
}

const gfExp = new Uint8Array(512);
const gfLog = new Uint8Array(256);
{
  let x = 1;
  for (let i = 0; i < 255; i++) {
    gfExp[i] = x;
    gfExp[i + 255] = x;
    gfLog[x] = i;
    x <<= 1;
    if (x & 0x100) x ^= 0x11d;
  }
  gfExp[510] = gfExp[0];
  gfExp[511] = gfExp[1];
}
const gfMul = (a, b) => (a === 0 || b === 0 ? 0 : gfExp[gfLog[a] + gfLog[b]]);
const gfInv = (a) => gfExp[255 - gfLog[a]];
const cauchyCoeff = (r, c) => {
  const xj = r & 63;
  if (xj === 0) return 1;
  const yi = 64 + (c % 192);
  return gfMul(yi, gfInv(xj ^ yi));
};

function makeData(len, seed) {
  const out = new Uint8Array(len);
  let r = BigInt(seed) ^ 0x9e3779b97f4a7c15n;
  const mask64 = 0xffffffffffffffffn;
  for (let i = 0; i < len; i++) {
    r = (r * 6364136223846793005n + 1442695040888963407n) & mask64;
    out[i] = Number((r >> 24n) & 0xffn);
  }
  return out;
}

function refParity(data, k, m) {
  const slen = Math.ceil(data.length / k);
  const parity = new Uint8Array(m * slen);
  for (let r = 0; r < m; r++) {
    const pOff = r * slen;
    for (let c = 0; c < k; c++) {
      const dStart = c * slen;
      if (dStart >= data.length) break;
      const copyLen = Math.min(slen, data.length - dStart);
      const coeff = cauchyCoeff(r, c);
      for (let i = 0; i < copyLen; i++) {
        parity[pOff + i] ^= gfMul(coeff, data[dStart + i]);
      }
    }
  }
  return { parity, slen };
}

function withBufs(sizes, fn) {
  const ptrs = sizes.map((sz) => {
    const p = ex.blood_alloc(Math.max(sz, 1), 16) >>> 0;
    assert.notEqual(p, 0, "blood_alloc failed");
    return p;
  });
  try {
    return fn(ptrs);
  } finally {
    for (let i = 0; i < ptrs.length; i++) {
      ex.blood_free(ptrs[i], Math.max(sizes[i], 1));
    }
  }
}

function testRoundtrip(label, dlen, k, m, dropDataIndices, seed) {
  const data = makeData(dlen, seed);
  const { parity: expectedParity, slen } = refParity(data, k, m);
  const parityBytes = m * slen;
  const totalBytes = (k + m) * slen;
  const outBytes = k * slen;

  withBufs([dlen, parityBytes, totalBytes, outBytes], ([dataP, parP, shardsP, outP]) => {
    new Uint8Array(ex.memory.buffer, dataP, dlen).set(data);
    const encRc = Number(ex.pulse_cauchy_encode_parity(dataP, dlen, k, m, parP, parityBytes));
    assert.equal(encRc, parityBytes, `${label}: encode rc`);

    const gotParity = new Uint8Array(ex.memory.buffer, parP, parityBytes).slice();
    assert.deepEqual(gotParity, expectedParity, `${label}: parity mismatch vs JS reference`);

    const dropped = new Set(dropDataIndices);
    const shards = new Uint8Array(totalBytes);
    let mask = 0;
    for (let c = 0; c < k; c++) {
      if (!dropped.has(c)) {
        const start = c * slen;
        const end = Math.min(start + slen, dlen);
        if (start < dlen) shards.set(data.subarray(start, end), start);
        mask = (mask | (1 << c)) >>> 0;
      }
    }
    for (let r = 0; r < m; r++) {
      shards.set(gotParity.subarray(r * slen, (r + 1) * slen), (k + r) * slen);
      mask = (mask | (1 << (k + r))) >>> 0;
    }

    new Uint8Array(ex.memory.buffer, shardsP, totalBytes).set(shards);
    const recRc = Number(ex.pulse_cauchy_recover(shardsP, totalBytes, mask >>> 0, slen, k, m, outP, outBytes));
    assert.equal(recRc, outBytes, `${label}: recover rc`);

    const recovered = new Uint8Array(ex.memory.buffer, outP, dlen).slice();
    assert.deepEqual(recovered, data, `${label}: recovered payload mismatch`);
  });
  console.log(`PASS ${label} (dlen=${dlen}, k=${k}, m=${m}, slen=${slen}, dropped=${dropDataIndices.length})`);
}

testRoundtrip("xor-fast-path-odd", 333, 5, 1, [2], 42);
testRoundtrip("multi-erasure-8+4", 8903, 8, 4, [0, 2, 4, 6], 20261226);
testRoundtrip("max-parity-16+16", 16001, 16, 16, Array.from({ length: 16 }, (_, i) => i), 777);
testRoundtrip("20pct-burst-10+4", 11200, 10, 4, [3, 4], 9001);

withBufs([16, 16], ([inP, outP]) => {
  assert.equal(Number(ex.pulse_cauchy_encode_parity(inP, 0, 4, 2, outP, 16)), -1);
  assert.equal(Number(ex.pulse_cauchy_encode_parity(inP, 16, 0, 2, outP, 16)), -4);
  assert.equal(Number(ex.pulse_cauchy_encode_parity(inP, 16, 4, 2, outP, 4)), -3);
  assert.equal(Number(ex.pulse_cauchy_recover(inP, 16, 0b0001, 4, 4, 2, outP, 16)), -3);
  assert.equal(Number(ex.pulse_cauchy_recover(inP, 24, 0b0001, 4, 4, 2, outP, 16)), -1);
});

console.log("ALL WASM CHECKS PASSED");
