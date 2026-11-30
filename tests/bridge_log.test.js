// SPDX-FileCopyrightText: 2026 Thomas Stoll
// SPDX-License-Identifier: Apache-2.0

"use strict";

const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const source = fs.readFileSync(path.join(__dirname, "..", "components", "test_control",
  "assets", "bridge.js"), "utf8");

function load() {
  const context = { document: { getElementById: () => null } };
  vm.runInNewContext(source, context);
  return context.EbcBridgeLog;
}

test("recognizes tester status frames and PC commands with checksums", () => {
  const { interpret, parseHex } = load();
  const status = interpret(parseHex("FA0C0000021E00000000000A013C000A0924F8"));
  assert.equal(status.ok, true);
  assert.match(status.text, /^Status frame, mode 0x0C \(C-CV active\), ident 9, U 0\.510 V, I 0\.00 A$/);
  const connect = interpret(parseHex("FA0500000000000005F8"));
  assert.equal(connect.text, "Command 0x05 (connect), parameters 0/0/0");
  assert.equal(connect.ok, true);
  const corrupt = interpret(parseHex("FA0500000000000004F8"));
  assert.equal(corrupt.ok, false);
  assert.match(corrupt.text, /CHECKSUM ERROR$/);
  assert.equal(interpret(parseHex("FA0102")).text, "Incomplete frame (no end marker)");
  assert.equal(interpret(parseHex("0102")).text, "Bytes without frame start");
});

test("merging replaces the growing newest line and ignores repeated older lines", () => {
  const { merge } = load();
  const lines = merge([], [{ seq: 0, us: 0, dir: 0, flags: 0, hex: "FA01" }]);
  merge(lines, [{ seq: 0, us: 0, dir: 0, flags: 0, hex: "FA0102" }, { seq: 1, us: 5, dir: 1, flags: 1, hex: "FA" }]);
  merge(lines, [{ seq: 0, us: 0, dir: 0, flags: 0, hex: "FA" }]);
  assert.deepEqual(lines.map(line => [line.seq, line.bytes.length]), [[0, 3], [1, 1]]);
});

test("labels diagnostic bytes sent by EBCTester itself", () => {
  const { formatLine, parseHex } = load();
  const connect = formatLine({ seq: 4, us: 0, dir: 1, flags: 4, bytes: parseHex("FA0500000000000005F8") });
  assert.equal(connect[3], "EBCTester → Tester");
  assert.equal(connect[6], "Diagnostic test: Command 0x05 (connect), parameters 0/0/0");
  assert.equal(connect[7], true);
  const text = formatLine({ seq: 5, us: 0, dir: 0, flags: 4, bytes: [...Buffer.from("EBCTester UART2 test\r\n")] });
  assert.equal(text[3], "EBCTester → PC");
  assert.equal(text[6], "Diagnostic test: Test text \"EBCTester UART2 test\"");
  assert.equal(text[7], true);
});
