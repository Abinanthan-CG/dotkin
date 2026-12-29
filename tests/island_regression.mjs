// Dotkin island JS regression checks for src/home/toys.js and src/home/ui.js.
// Run: node tests/island_regression.mjs

import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import assert from "node:assert/strict";

const root = path.resolve(import.meta.dirname, "..");
const toysSrc = fs.readFileSync(path.join(root, "src", "home", "toys.js"), "utf8");
const uiSrc = fs.readFileSync(path.join(root, "src", "home", "ui.js"), "utf8");
const htmlSrc = fs.readFileSync(path.join(root, "src", "home", "home.html"), "utf8");

// --- Test 1: Unreachable right-shoreline hand-held biscuit must not trap a pet forever ---
{
  const R = 330;
  const coast = (a) => R * (1 + 0.04 * Math.sin(3 * a) + 0.03 * Math.cos(2 * a));
  const SOLID = [];
  const SPOTS = [];
  const ITEMS = [];
  const HEARTS = [];
  const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, v));
  const mix = (a, b, t) => a + (b - a) * t;
  const stands = (x, z) => Math.hypot(x, z) < coast(Math.atan2(x, z)) - 50;
  const lying = () => null;
  const gate = () => [0, 0];
  const route = (_p, _x0, _z0, x1, z1) => [[x1, z1]];
  const stopActs = () => {};
  const stopFeed = (p) => {
    if (p.food && p.food.by === p) p.food.by = null;
    p.food = null;
    p.eating = 0;
    p.settle = 0;
  };

  const pet = {
    i: 0,
    x: 0,
    z: 0,
    X: 0,
    Z: 0,
    y: 0,
    yaw: -0.92,
    v: 0,
    way: [],
    fast: 140,
    pace: 85,
    hungry: 50,
    look: 0,
    eating: 0,
    mouth: 0,
    k: { hurry: 1.0, heavy: false, slow: 0.2, lazy: null },
  };

  function wander(p, dt) {
    if (!p.way.length) return;
    const [tx, tz] = p.way[0];
    const dx = tx - p.x;
    const dz = tz - p.z;
    const far = Math.hypot(dx, dz);
    if (far < 2) {
      p.way.shift();
      return;
    }
    const step = Math.min(far, (p.rush || p.pace) * dt);
    p.x += (dx / far) * step;
    p.z += (dz / far) * step;
    const r = Math.hypot(p.x, p.z);
    const most = coast(Math.atan2(p.x, p.z)) - 46;
    if (r > most) {
      p.x *= most / r;
      p.z *= most / r;
    }
    p.X = p.x;
    p.Z = p.z;
  }

  const sandbox = {
    Math,
    Set,
    Object,
    performance: { now: () => 0 },
    setTimeout: () => 0,
    TAU: Math.PI * 2,
    COS: 0.78,
    S: 1,
    turn: 0,
    held: null,
    ITEMS,
    SOLID,
    SPOTS,
    HEARTS,
    pets: [pet],
    canvas: { classList: { add() {}, remove() {} } },
    HOLDING: () => {},
    onFloor: (x, y) => [x, y],
    coast,
    stands,
    lying,
    gate,
    route,
    wander,
    stopActs,
    stopFeed,
    clamp,
    mix,
    wasm: { touch() {} },
  };
  vm.createContext(sandbox);
  vm.runInContext(toysSrc, sandbox);

  // Hold a biscuit right at the right shoreline (inside coast, outside stands).
  const shoreR = coast(Math.PI / 2) - 5;
  sandbox.hand = {
    k: "treat",
    x: shoreR,
    y: 30,
    z: 0,
    tx: shoreR,
    tz: 0,
    bites: 3,
    on: true,
    held: true,
    quick: 0,
    by: null,
  };

  let finishedOrAte = false;
  for (let step = 0; step < 60 * 30; step++) {
    const dt = 1 / 60;
    sandbox.throws(dt);
    const claimed = sandbox.feeds(pet, dt);
    if (!claimed && step > 60) {
      finishedOrAte = true;
      break;
    }
    if (sandbox.hand.bites < 3) {
      finishedOrAte = true;
      break;
    }
  }
  assert.ok(
    finishedOrAte,
    "Pet must either eat the shoreline biscuit or give up cleanly instead of chasing forever"
  );
  console.log("[PASS] JS1 Shoreline hand-held biscuit resolves cleanly (bites left:", sandbox.hand.bites, ")");
}

// --- Test 2: ui.js clears preview drag turnFrom on fillIn() and window pointerup/cancel/blur ---
{
  assert.match(
    uiSrc,
    /function fillIn\(\)\{turnFrom=null;/,
    "fillIn() must clear turnFrom so resize mid-drag cannot leave preview stuck rotating"
  );
  assert.match(
    uiSrc,
    /for\(const n of \["pointerup","pointercancel","blur"\]\)addEventListener\(n,\(\)=>turnFrom=null\)/,
    "global pointerup/pointercancel/blur listeners must clear turnFrom even if released outside panel"
  );
  assert.ok(htmlSrc.includes("@TOYS@"), "home.html must embed toys.js");
  console.log("[PASS] JS2 ui.js preview drag turnFrom cleanup verified");
}

console.log("ALL_JS_REGRESSION_TESTS_PASSED");
