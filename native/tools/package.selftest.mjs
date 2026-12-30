// package.mjs の check の確かめ (ビルドは要らない)。node --test native/tools/package.selftest.mjs
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { after, test } from 'node:test';

import { PackageError, check, make } from './package.mjs';

const REVISION = 'a'.repeat(40);
const root = mkdtempSync(join(tmpdir(), 'package-test-'));
after(() => rmSync(root, { recursive: true, force: true }));
let made = 0;

function packed(change = {}, program = 'concordia') {
  const from = join(root, `from-${++made}`);
  const inside = join(root, `inside-${made}`);
  mkdirSync(from);
  mkdirSync(inside);
  writeFileSync(join(inside, program), 'x');
  execFileSync('tar', ['-czf', `${program}.tar.gz`, '-C', `../inside-${made}`, '.'], { cwd: from });
  const sha256 = createHash('sha256').update(readFileSync(join(from, `${program}.tar.gz`))).digest('hex');
  writeFileSync(join(from, 'MANIFEST.json'), JSON.stringify({ service: program, revision: REVISION, platform: process.platform, arch: process.arch, web: false, sha256, ...change }));
  return { from, to: join(root, `to-${made}`), revision: REVISION };
}

test('合っていれば広げて、MANIFEST も置く', () => {
  const box = packed();
  assert.equal(check(box).revision, REVISION);
  assert.deepEqual(readdirSync(box.to).sort(), ['MANIFEST.json', 'concordia']);
});

test('コミット・OS・CPU・中身のどれかが違えば、広げない', () => {
  for (const change of [{ revision: 'b'.repeat(40) }, { platform: 'other' }, { arch: 'other' }, { sha256: '0'.repeat(64) }]) {
    const box = packed(change);
    assert.throws(() => check(box), PackageError);
    assert.equal(existsSync(box.to), false);
  }
});

test('空でないフォルダには広げず、中の物も変えない', () => {
  const box = packed();
  mkdirSync(box.to);
  writeFileSync(join(box.to, 'concordia'), 'running');
  assert.throws(() => check(box), PackageError);
  assert.equal(readFileSync(join(box.to, 'concordia'), 'utf8'), 'running');
});

test('コミットの短い名前や枝の名前は受け付けない', () => {
  assert.throws(() => check({ ...packed(), revision: 'main' }), PackageError);
  assert.throws(() => make({ build: root, revision: 'aaaaaaaa', out: join(root, 'never') }), PackageError);
  assert.equal(existsSync(join(root, 'never')), false);
});

test('ワーカーは別の 1 組。知らない service と、ワーカーに画面を入れることは断る', () => {
  const box = packed({}, 'concordia-worker');
  assert.equal(check(box).service, 'concordia-worker');
  assert.deepEqual(readdirSync(box.to).sort(), ['MANIFEST.json', 'concordia-worker']);
  assert.throws(() => check(packed({ service: '../x' })), PackageError);
  assert.throws(() => check(packed({ service: 'concordia-worker' })), PackageError);
  assert.throws(() => make({ build: root, revision: REVISION, out: join(root, 'never'), service: 'concordia-worker', web: root }), PackageError);
  assert.equal(existsSync(join(root, 'never')), false);
});
