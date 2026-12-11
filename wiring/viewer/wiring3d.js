// SPDX-License-Identifier: Apache-2.0
// Hardcraft wiring in 3D: draws a wiring.scene.json (made by wiring.py) with three.js. Boards lie on a table, jumper
// wires arc from header pin to header pin in their ribbon colours; turn, zoom, point at a wire to see its net, click
// a board to see the module.
//
//   import { mount } from "./wiring3d.js";
//   mount(document.getElementById("view"), "wiring.scene.json");
//
// The page maps "three" and "three/addons/" in an import map.
import * as THREE from "three";
import { OrbitControls } from "three/addons/controls/OrbitControls.js";

const PX = 14;                         // texture pixels per millimetre on board tops

// table (x, y, z up) to three.js (x, y up, z towards the viewer)
const V = (p) => new THREE.Vector3(p[0], p[2], -p[1]);

function canvasTexture(w, h, draw) {
  const c = document.createElement("canvas");
  c.width = Math.max(4, Math.round(w)); c.height = Math.max(4, Math.round(h));
  draw(c.getContext("2d"), c.width, c.height);
  const t = new THREE.CanvasTexture(c);
  t.colorSpace = THREE.SRGBColorSpace;
  t.anisotropy = 8;
  return t;
}

// The table: billiard cloth stretched tight, in a mahogany frame with its cushions and diamond sights.
const CLOTH = "#0c5c3c", WOOD = "#5b2614";

function noiseCanvas(n, base, amp, streak) {
  const c = document.createElement("canvas"); c.width = c.height = n;
  const g = c.getContext("2d"), img = g.createImageData(n, n);
  const [r0, g0, b0] = [1, 3, 5].map((i) => parseInt(base.slice(i, i + 2), 16));
  const rows = Array.from({ length: n }, () => (Math.random() - 0.5) * streak);
  for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) {
    const k = (Math.random() - 0.5) * amp + rows[y], i = (y * n + x) * 4;
    img.data[i] = r0 + k; img.data[i + 1] = g0 + k; img.data[i + 2] = b0 + k; img.data[i + 3] = 255;
  }
  g.putImageData(img, 0, 0);
  return c;
}

function clothMaterial(w, h) {
  const map = new THREE.CanvasTexture(noiseCanvas(256, CLOTH, 10, 3));
  map.colorSpace = THREE.SRGBColorSpace;
  const bump = new THREE.CanvasTexture(noiseCanvas(256, "#808080", 60, 8));
  for (const t of [map, bump]) { t.wrapS = t.wrapT = THREE.RepeatWrapping; t.repeat.set(w / 18, h / 18); t.anisotropy = 8; }
  return new THREE.MeshPhysicalMaterial({ map, bumpMap: bump, bumpScale: 0.25, roughness: 0.92,
                                          sheen: 1, sheenColor: new THREE.Color("#3f9e72"), sheenRoughness: 0.55 });
}

function woodMaterial() {
  const c = document.createElement("canvas"); c.width = 512; c.height = 64;
  const g = c.getContext("2d");
  g.fillStyle = WOOD; g.fillRect(0, 0, 512, 64);
  for (let i = 0; i < 90; i++) {                     // the grain, running along the rail
    const y = Math.random() * 64, a = 0.04 + Math.random() * 0.1;
    g.strokeStyle = Math.random() < 0.5 ? `rgba(20,6,2,${a})` : `rgba(140,70,40,${a})`;
    g.lineWidth = 0.5 + Math.random() * 2;
    g.beginPath(); g.moveTo(0, y);
    for (let x = 0; x <= 512; x += 32) g.lineTo(x, y + Math.sin(x / 60 + i) * 2.5);
    g.stroke();
  }
  const t = new THREE.CanvasTexture(c); t.colorSpace = THREE.SRGBColorSpace; t.wrapS = t.wrapT = THREE.RepeatWrapping;
  return new THREE.MeshPhysicalMaterial({ map: t, roughness: 0.38, clearcoat: 0.8, clearcoatRoughness: 0.18 });
}

function buildTable(box) {
  const g = new THREE.Group();
  const m = 55, rail = 42, cush = 9;
  const x0 = box.min.x - m, x1 = box.max.x + m, z0 = box.min.z - m, z1 = box.max.z + m;
  const W = x1 - x0, D = z1 - z0, cx = (x0 + x1) / 2, cz = (z0 + z1) / 2;
  const cloth = new THREE.Mesh(new THREE.PlaneGeometry(W + 2 * cush, D + 2 * cush), clothMaterial(W, D));
  cloth.rotation.x = -Math.PI / 2;
  cloth.position.set(cx, 0, cz);
  cloth.receiveShadow = true;
  g.add(cloth);
  const wood = woodMaterial(), cushion = clothMaterial(40, 4);
  const pearl = new THREE.MeshPhysicalMaterial({ color: "#f3ead6", roughness: 0.25, clearcoat: 1, iridescence: 0.4 });
  for (const [len, along, at, rot] of [[W + 2 * rail + 2 * cush, "x", z0 - cush - rail / 2, 0], [W + 2 * rail + 2 * cush, "x", z1 + cush + rail / 2, 0],
                                        [D + 2 * cush, "z", x0 - cush - rail / 2, 1], [D + 2 * cush, "z", x1 + cush + rail / 2, 1]]) {
    const r = new THREE.Mesh(new THREE.BoxGeometry(along === "x" ? len : rail, 16, along === "x" ? rail : len), wood);
    if (along === "z") r.material = wood.clone(), r.material.map = wood.map.clone(), r.material.map.rotation = Math.PI / 2;
    r.position.set(along === "x" ? cx : at, 8, along === "x" ? at : cz);
    r.castShadow = r.receiveShadow = true;
    g.add(r);
    // the cushion: cloth over rubber, a little lower than the rail, on its inner side
    const inner = along === "x" ? (at < cz ? at + rail / 2 + cush / 2 : at - rail / 2 - cush / 2) : (at < cx ? at + rail / 2 + cush / 2 : at - rail / 2 - cush / 2);
    const c = new THREE.Mesh(new THREE.BoxGeometry(along === "x" ? W + 2 * cush : cush, 11, along === "x" ? cush : D), cushion);
    c.position.set(along === "x" ? cx : inner, 5.5, along === "x" ? inner : cz);
    c.receiveShadow = true;
    g.add(c);
    // diamond sights, evenly along the rail
    const n = Math.max(2, Math.round(len / 90));
    for (let i = 1; i < n; i++) {
      const d = new THREE.Mesh(new THREE.SphereGeometry(2.2, 16, 8), pearl);
      d.scale.set(1, 0.25, 1.7);
      const t = -len / 2 + (len * i) / n;
      d.position.set(along === "x" ? cx + t : at, 16.1, along === "x" ? at : cz + t);
      if (along === "z") d.rotation.y = Math.PI / 2;
      g.add(d);
    }
  }
  return g;
}

// the board's top: mask colour, holes, silkscreen pin names and the module's name
function boardTop(b) {
  const [w, h] = b.size;
  return canvasTexture(w * PX, h * PX, (g, W, H) => {
    const X = (x) => x * PX, Y = (y) => H - y * PX;
    g.fillStyle = b.colour; g.fillRect(0, 0, W, H);
    if (b.mask === false) return;
    g.strokeStyle = "rgba(255,255,255,.08)"; g.lineWidth = 2; g.strokeRect(6, 6, W - 12, H - 12);
    for (const o of b.holes || []) {
      g.fillStyle = "#c8a24a"; g.beginPath(); g.arc(X(o.x), Y(o.y), (o.d / 2 + 0.6) * PX, 0, 7); g.fill();
      g.fillStyle = "#15171a"; g.beginPath(); g.arc(X(o.x), Y(o.y), (o.d / 2) * PX, 0, 7); g.fill();
    }
    g.fillStyle = b.silk || "#f4f1ea";
    g.textBaseline = "middle";
    for (const c of b.headers) {
      const along = c.dir === "x" || c.dir === "-x";
      for (const p of c.pins) {
        // pads
        if (c.type === "header") {
          g.fillStyle = "#c8a24a"; g.beginPath(); g.arc(X(p.x), Y(p.y), 0.85 * PX, 0, 7); g.fill();
          g.fillStyle = b.silk || "#f4f1ea";
        }
        // the name beside the pin, on the side away from the board edge it sits at
        const size = Math.min(1.25, c.pitch * 0.5) * PX;
        g.font = `600 ${size}px ui-monospace, Menlo, monospace`;
        g.save();
        if (along) {
          const up = p.y < h / 2 ? 1 : -1;
          g.translate(X(p.x), Y(p.y + up * (c.type === "header" ? 2.0 : 3.6)));
          g.rotate(-Math.PI / 2);
          g.textAlign = up > 0 ? "left" : "right";
        } else {
          const right = p.x < w / 2 ? 1 : -1;
          g.translate(X(p.x + right * 2.0), Y(p.y));
          g.textAlign = right > 0 ? "left" : "right";
        }
        g.fillText(p.name, 0, 0);
        g.restore();
      }
    }
    // the name, where the board has room for it
    if (!b.controller && !(b.parts || []).length) {
      g.font = `700 ${Math.min(2.4, h / 6) * PX}px Inter, Helvetica, Arial, sans-serif`;
      g.textAlign = "center";
      g.fillText(b.label, W / 2, H * 0.5);
    }
  });
}

function labelTexture(text, sub, colour = "#22262b", bg = "rgba(255,255,255,.92)") {
  const f = 44, pad = 18;
  const c = document.createElement("canvas"), g = c.getContext("2d");
  g.font = `700 ${f}px Inter, Helvetica, Arial, sans-serif`;
  const w1 = g.measureText(text).width;
  g.font = `500 ${f * 0.62}px Inter, Helvetica, Arial, sans-serif`;
  const w2 = sub ? g.measureText(sub).width : 0;
  c.width = Math.ceil(Math.max(w1, w2) + pad * 2); c.height = sub ? f * 2 + pad : f + pad * 1.6;
  g.fillStyle = bg; g.beginPath(); g.roundRect(0, 0, c.width, c.height, 18); g.fill();
  g.fillStyle = colour; g.textBaseline = "top";
  g.font = `700 ${f}px Inter, Helvetica, Arial, sans-serif`; g.fillText(text, pad, pad * 0.8);
  if (sub) { g.fillStyle = "#6d6c66"; g.font = `500 ${f * 0.62}px Inter, Helvetica, Arial, sans-serif`; g.fillText(sub, pad, pad * 0.8 + f * 1.1); }
  const t = new THREE.CanvasTexture(c); t.colorSpace = THREE.SRGBColorSpace;
  return { t, aspect: c.width / c.height };
}

function sprite(text, sub, at, height = 5, colour, bg) {
  const { t, aspect } = labelTexture(text, sub, colour, bg);
  const s = new THREE.Sprite(new THREE.SpriteMaterial({ map: t, depthTest: false, transparent: true }));
  s.scale.set(height * aspect, height, 1);
  s.position.copy(at);
  s.renderOrder = 10;
  return s;
}

const metal = (hex) => /^#(c|b|d)/i.test(hex);

function buildBoard(b, dims, pins, labels) {
  const g = new THREE.Group();
  const [w, h] = b.size, t = b.thickness, z0 = b.standoff ?? dims.standoff, top = z0 + t;
  // the board: mask colour on the sides, the drawn top
  const side = new THREE.MeshStandardMaterial({ color: b.colour, roughness: 0.7 });
  const edge = new THREE.MeshStandardMaterial({ color: "#d8cfa8", roughness: 0.8 });   // FR4 edge
  const topm = new THREE.MeshStandardMaterial({ map: boardTop(b), roughness: 0.55 });
  const board = new THREE.Mesh(new THREE.BoxGeometry(w, t, h), [edge, edge, topm, side, edge, edge]);
  board.position.set(w / 2, z0 + t / 2, -h / 2);
  board.castShadow = board.receiveShadow = true;
  board.userData.board = b;
  g.add(board);
  // parts on it
  for (const p of b.parts || []) {
    const m = new THREE.MeshStandardMaterial({ color: p.colour || "#2b2d30", roughness: metal(p.colour || "") ? 0.35 : 0.6,
                                               metalness: metal(p.colour || "") ? 0.8 : 0.05 });
    let box;
    if (p.shape === "led") {                     // a 5 mm LED standing up: a cylinder with a dome, tinted clear
      m.transparent = true; m.opacity = 0.85; m.roughness = 0.15;
      box = new THREE.Group();
      const r = p.w / 2, body = new THREE.Mesh(new THREE.CylinderGeometry(r, r * 1.1, p.z - r, 24), m);
      body.position.y = (p.z - r) / 2;
      const dome = new THREE.Mesh(new THREE.SphereGeometry(r, 24, 12, 0, Math.PI * 2, 0, Math.PI / 2), m);
      dome.position.y = p.z - r;
      box.add(body, dome);
      box.position.set(p.x, top, -p.y);
    } else if (p.shape === "dome") {              // a lens
      box = new THREE.Mesh(new THREE.SphereGeometry(p.w / 2, 24, 12, 0, Math.PI * 2, 0, Math.PI / 2), m);
      box.scale.y = p.z / (p.w / 2);
      box.position.set(p.x, top, -p.y);
    } else if (p.shape === "resistor") {          // a leaded resistor lying down
      box = new THREE.Mesh(new THREE.CylinderGeometry(p.h / 2, p.h / 2, p.w, 16), m);
      box.rotation.z = Math.PI / 2;
      box.position.set(p.x, top + p.h / 2, -p.y);
    } else {
      box = new THREE.Mesh(new THREE.BoxGeometry(p.w, Math.max(p.z, 0.04), p.h), m);
      box.position.set(p.x, top + Math.max(p.z, 0.04) / 2, -p.y);
    }
    box.castShadow = box.receiveShadow = p.z > 0.2;
    box.userData.board = b;
    g.add(box);
    if (p.w >= 3 && p.h >= 3 && p.z >= 0.5 && p.what) {
      const tex = canvasTexture(p.w * PX * 2, p.h * PX * 2, (c, W, H) => {
        c.fillStyle = "rgba(255,255,255,.55)"; c.textAlign = "center"; c.textBaseline = "middle";
        c.font = `600 ${Math.min(H / 4, W / (p.what.length * 0.62))}px ui-monospace, Menlo, monospace`;
        c.fillText(p.what, W / 2, H / 2);
      });
      const lab = new THREE.Mesh(new THREE.PlaneGeometry(p.w * 0.9, p.h * 0.9),
                                 new THREE.MeshBasicMaterial({ map: tex, transparent: true }));
      lab.rotation.x = -Math.PI / 2;
      lab.position.set(p.x, top + p.z + 0.01, -p.y);
      g.add(lab);
    }
  }
  // headers: black plastic and gold pins (pins pointing up, wires come from above)
  const plastic = new THREE.MeshStandardMaterial({ color: "#1b1c1e", roughness: 0.8 });
  for (const c of b.headers) {
    const n = c.pins.length, a = c.pins[0], z = c.pins[n - 1];
    const cx = (a.x + z.x) / 2, cy = (a.y + z.y) / 2;
    const along = c.dir === "x" || c.dir === "-x";
    if (c.type === "header" && !c.unused) {
      const L = n * c.pitch;
      const body = new THREE.Mesh(new THREE.BoxGeometry(along ? L : 2.5, dims.header_body, along ? 2.5 : L), plastic);
      body.position.set(cx, top + dims.header_body / 2, -cy);
      body.castShadow = true;
      g.add(body);
      for (const p of c.pins) pins.push([b, p.x, p.y, top]);
    } else if (c.type === "leads") {
      // legs straight out of the body's edge
      const fx = { x: 1, "-x": -1 }[c.faces] || 0, fy = { y: 1, "-y": -1 }[c.faces] || 0;
      const leg = new THREE.MeshStandardMaterial({ color: "#d9dde2", metalness: 0.45, roughness: 0.3 });
      for (const p of c.pins) {
        const L = b.leg || 12;
        const m = new THREE.Mesh(new THREE.BoxGeometry(fx ? L : 0.5, 0.45, fx ? 0.5 : L), leg);
        m.position.set(p.x + fx * L / 2, z0 + t / 2, -(p.y + fy * L / 2));
        m.castShadow = true;
        g.add(m);
      }
    } else if (c.type === "grove" || c.type === "qwiic") {
      // the socket and the cable's plug in it
      const L = (n - 1) * c.pitch + (c.type === "grove" ? 4 : 2.5), D = c.type === "grove" ? 6 : 4, H = c.type === "grove" ? 4.6 : 3;
      const fx = { x: 1, "-x": -1 }[c.faces] || 0, fy = { y: 1, "-y": -1 }[c.faces] || 0;
      const sock = new THREE.Mesh(new THREE.BoxGeometry(fx ? D : L, H, fx ? L : D),
                                  new THREE.MeshStandardMaterial({ color: c.type === "grove" ? "#f3f1ea" : "#f0ede4", roughness: 0.5 }));
      sock.position.set(cx, top + H / 2, -cy);
      sock.castShadow = true;
      g.add(sock);
      const plug = new THREE.Mesh(new THREE.BoxGeometry(fx ? D * 0.9 : L * 0.86, H * 0.8, fx ? L * 0.86 : D * 0.9),
                                  new THREE.MeshStandardMaterial({ color: "#2a2b2e", roughness: 0.6 }));
      plug.position.set(cx + fx * D * 0.7, top + H * 0.5, -(cy + fy * D * 0.7));
      plug.castShadow = true;
      if (!c.unused) g.add(plug);
    }
  }
  g.position.set(b.pos[0], 0, -b.pos[1]);
  g.rotation.y = (b.rot * Math.PI) / 180;
  // its name above it, and a warning where its pin order is not checked
  const centre = new THREE.Vector3(w / 2, top + 10, -h / 2).applyMatrix4(new THREE.Matrix4().makeRotationY(g.rotation.y)).add(g.position);
  labels.add(sprite(b.label, b.what ? String(b.what).slice(0, 38) : "", centre, b.controller ? 7 : 6.2));
  if (b.verified === "no") {
    const warn = centre.clone(); warn.y += 7;
    labels.add(sprite("check pins", null, warn, 4, "#5a3b00", "rgba(255,190,60,.95)"));
  }
  return g;
}

function buildWire(wire, dims, group, hits) {
  const a = V(wire.a.p), b = V(wire.b.p);
  const da = V(wire.a.d), db = V(wire.b.d);
  const dist = a.distanceTo(b);
  const L = Math.min(Math.max(dist * 0.42, 14), 70);
  const curve = new THREE.CubicBezierCurve3(a, a.clone().addScaledVector(da, L), b.clone().addScaledVector(db, L), b);
  const hex = wire.colour_name === "white" ? "#f4f3ee" : wire.colour_name === "black" ? "#2c2f34" : wire.colour;
  const mat = new THREE.MeshStandardMaterial({ color: hex, roughness: 0.42, metalness: 0.0 });
  const tube = new THREE.Mesh(new THREE.TubeGeometry(curve, 72, 0.62, 10, false), mat);
  tube.castShadow = true;
  tube.userData.wire = wire;
  group.add(tube);
  hits.push(tube);
  const housing = new THREE.MeshStandardMaterial({ color: "#1a1b1d", roughness: 0.55 });
  for (const e of [wire.a, wire.b]) {
    if (e.hold === "housing-flat" && e.pinpos) {
      // a housing lying down on a leg, pointing the way the wire leaves
      const p0 = V(e.pinpos), p1 = V(e.p), len = p0.distanceTo(p1);
      const box = new THREE.Mesh(new THREE.BoxGeometry(2.3, 2.3, len), housing);
      box.position.copy(p0).lerp(p1, 0.5);
      box.lookAt(p1);
      box.castShadow = true;
      box.userData.wire = wire;
      group.add(box);
      hits.push(box);
    }
    if ((e.hold === "housing") && e.pinpos) {
      const p0 = V(e.pinpos), p1 = V(e.p), hgt = p1.y - p0.y;
      const box = new THREE.Mesh(new THREE.BoxGeometry(2.3, hgt, 2.3), housing);
      box.position.set(p0.x, p0.y + hgt / 2, p0.z);
      box.castShadow = true;
      box.userData.wire = wire;
      group.add(box);
      hits.push(box);
      // the coloured wire's sleeve at the housing top
      const cap = new THREE.Mesh(new THREE.CylinderGeometry(0.75, 0.75, 1.4, 12), mat);
      cap.position.set(p1.x, p1.y - 0.3, p1.z);
      group.add(cap);
    }
  }
  return tube;
}

export function mount(el, sceneUrl, opts = {}) {
  el.classList.add("w3d");
  el.innerHTML = `<div class="w3d-tip" hidden></div><div class="w3d-info" hidden></div>
    <div class="w3d-tools"><button data-v="angle">Angle</button><button data-v="top">Top</button>
    <button data-v="front">Front</button><button data-v="labels" aria-pressed="true">Labels</button>
    <button data-v="full">⤢</button></div><div class="w3d-legend"></div><div class="w3d-wait">Loading 3D view…</div>`;
  const tip = el.querySelector(".w3d-tip"), info = el.querySelector(".w3d-info");
  const renderer = new THREE.WebGLRenderer({ antialias: true, alpha: true });
  renderer.setPixelRatio(Math.min(devicePixelRatio, 2));
  renderer.shadowMap.enabled = true;
  renderer.shadowMap.type = THREE.PCFSoftShadowMap;
  renderer.toneMapping = THREE.ACESFilmicToneMapping;
  renderer.toneMappingExposure = 1.05;
  el.prepend(renderer.domElement);

  const scene = new THREE.Scene();
  const camera = new THREE.PerspectiveCamera(32, 1, 1, 5000);
  const controls = new OrbitControls(camera, renderer.domElement);
  controls.enableDamping = true;
  controls.maxPolarAngle = Math.PI * 0.49;
  controls.minDistance = 25;
  controls.maxDistance = 900;
  controls.screenSpacePanning = true;

  scene.add(new THREE.HemisphereLight("#fff6e6", "#3a2a1c", 1.25));
  const sun = new THREE.DirectionalLight("#fff4e0", 2.4);       // the lamp over the table
  sun.position.set(-120, 260, 160);
  sun.castShadow = true;
  sun.shadow.mapSize.set(2048, 2048);
  Object.assign(sun.shadow.camera, { left: -200, right: 200, top: 200, bottom: -200, near: 10, far: 800 });
  sun.shadow.bias = -0.0004;
  sun.shadow.radius = 4;
  scene.add(sun);
  const fill = new THREE.DirectionalLight("#dfe8ff", 0.5);
  fill.position.set(150, 120, -120);
  scene.add(fill);

  renderer.setClearColor("#15100c", 1);

  const labels = new THREE.Group();
  const wires = new THREE.Group();
  const boards = new THREE.Group();
  scene.add(labels, wires, boards);
  const hits = [];
  let views = {}, need = true;

  fetch(sceneUrl).then((r) => r.json()).then((s) => {
    const pins = [];
    for (const b of s.boards) boards.add(buildBoard(b, s.dims, pins, labels));
    // all header pins in one instanced mesh
    const pinGeo = new THREE.BoxGeometry(0.64, s.dims.header_body + s.dims.pin_above + 2.5, 0.64);
    const pinMat = new THREE.MeshStandardMaterial({ color: "#e2bd5a", metalness: 0.45, roughness: 0.32 });
    const inst = new THREE.InstancedMesh(pinGeo, pinMat, pins.length);
    const m = new THREE.Matrix4(), q = new THREE.Quaternion(), one = new THREE.Vector3(1, 1, 1);
    pins.forEach(([b, x, y, top], i) => {
      const r = new THREE.Matrix4().makeRotationY((b.rot * Math.PI) / 180);
      const p = new THREE.Vector3(x, top - 2.5 + (s.dims.header_body + s.dims.pin_above + 2.5) / 2, -y).applyMatrix4(r);
      p.x += b.pos[0]; p.z += -b.pos[1];
      inst.setMatrixAt(i, m.compose(p, q, one));
    });
    inst.castShadow = true;
    scene.add(inst);
    for (const w of s.wires) buildWire(w, s.dims, wires, hits);
    for (const o of boards.children) o.traverse((x) => x.userData.board && hits.push(x));

    // fit the views to what is on the table
    const box = new THREE.Box3().setFromObject(boards).union(new THREE.Box3().setFromObject(wires));
    const c = box.getCenter(new THREE.Vector3()), size = box.getSize(new THREE.Vector3());
    scene.add(buildTable(box));
    const r = Math.max(size.x, size.z) * 0.5;
    const d = r / Math.tan((camera.fov * Math.PI) / 360) * (s.wires.length ? 0.86 : 1.35);
    views = {
      angle: [new THREE.Vector3(c.x - r * 0.25, d * 0.78, c.z + d * 0.72), c],
      top: [new THREE.Vector3(c.x, d * 1.12, c.z + 0.01), c],
      front: [new THREE.Vector3(c.x, d * 0.22, c.z + d * 1.0), c.clone().setY(8)],
    };
    controls.minDistance = Math.max(8, r * 0.5);
    go("angle", false);
    if (opts.labels === false) {
      labels.visible = false;
      el.querySelector('[data-v="labels"]').setAttribute("aria-pressed", "false");
    }
    if (!(s.legend || []).length || opts.legend === false) el.querySelector(".w3d-legend").remove();
    else el.querySelector(".w3d-legend").innerHTML = (s.legend || []).map((l) =>
      `<span><i style="background:${l.hex}"></i>${l.colour}<em>${l.means}</em></span>`).join("");
    el.querySelector(".w3d-wait").remove();
    need = true;
  }).catch((e) => { el.querySelector(".w3d-wait").textContent = "Could not load the 3D view: " + e.message; });

  let anim = null;
  function go(v, smooth = true) {
    const [p, t] = views[v];
    if (!smooth) { camera.position.copy(p); controls.target.copy(t); controls.update(); need = true; return; }
    const p0 = camera.position.clone(), t0 = controls.target.clone(), t1 = performance.now();
    anim = (now) => {
      const k = Math.min((now - t1) / 650, 1), e = k < 0.5 ? 2 * k * k : 1 - (-2 * k + 2) ** 2 / 2;
      camera.position.lerpVectors(p0, p, e); controls.target.lerpVectors(t0, t, e);
      if (k >= 1) anim = null;
    };
  }
  el.querySelector(".w3d-tools").addEventListener("click", (e) => {
    const v = e.target.dataset.v;
    if (!v) return;
    if (v === "labels") { labels.visible = !labels.visible; e.target.setAttribute("aria-pressed", labels.visible); need = true; }
    else if (v === "full") { document.fullscreenElement ? document.exitFullscreen() : el.requestFullscreen?.(); }
    else go(v);
  });

  // pointing and clicking
  const ray = new THREE.Raycaster(), ptr = new THREE.Vector2();
  let hot = null;
  const glow = (o, on) => o && o.userData.wire && wires.children.filter((x) => x.userData.wire === o.userData.wire)
    .forEach((x) => { if (x.material.emissive) { x.material.emissive.set(on ? "#555" : "#000"); } });
  function pick(ev) {
    const r = renderer.domElement.getBoundingClientRect();
    ptr.set(((ev.clientX - r.left) / r.width) * 2 - 1, -((ev.clientY - r.top) / r.height) * 2 + 1);
    ray.setFromCamera(ptr, camera);
    return ray.intersectObjects(hits, false)[0]?.object || null;
  }
  const boardName = (id) => (lastScene?.boards.find((b) => b.id === id) || {}).label || id;
  let lastScene = null;
  fetch(sceneUrl).then((r) => r.json()).then((s) => (lastScene = s));
  renderer.domElement.addEventListener("pointermove", (ev) => {
    const o = pick(ev);
    if (o !== hot) { glow(hot, false); hot = o; glow(hot, true); need = true; }
    const w = o?.userData.wire;
    if (w) {
      tip.hidden = false;
      tip.innerHTML = `<b>${w.net}</b> <i style="background:${w.colour}"></i>${w.colour_name}${w.cable ? " (" + w.cable + " cable)" : ""}<br>` +
        `${boardName(w.a.board)} ${w.a.n} ${w.a.pin} → ${boardName(w.b.board)} ${w.b.pin}`;
      const r = el.getBoundingClientRect();
      tip.style.left = ev.clientX - r.left + 14 + "px"; tip.style.top = ev.clientY - r.top + 14 + "px";
    } else tip.hidden = true;
    renderer.domElement.style.cursor = o ? "pointer" : "";
  });
  renderer.domElement.addEventListener("click", (ev) => {
    const b = pick(ev)?.userData.board;
    if (!b) { info.hidden = true; return; }
    const row = (k, v) => (v ? `<tr><th>${k}</th><td>${v}</td></tr>` : "");
    info.hidden = false;
    info.innerHTML = `<button class="w3d-x" aria-label="Close">×</button><h3>${b.label}</h3><table>` +
      row("Module", b.name) + row("Maker", [b.maker, b.part].filter(Boolean).join(" ")) + row("What", b.what) +
      row("Supply", b.supply ? b.supply.join(" – ") + " V" : "") + row("I²C", (b.i2c || []).join(", ")) +
      row("Pin order", { maker: "maker's documentation", module: "checked on a module", no: "<b>not checked</b>" }[b.verified] || b.verified) +
      row("Size", b.size.join(" × ") + " mm" + (b.guessed ? " (shape estimated)" : "")) + `</table>`;
    info.querySelector(".w3d-x").onclick = () => (info.hidden = true);
  });

  function resize() {
    const w = el.clientWidth, h = el.clientHeight;
    renderer.setSize(w, h, false);
    camera.aspect = w / h; camera.updateProjectionMatrix(); need = true;
  }
  new ResizeObserver(resize).observe(el);
  controls.addEventListener("change", () => (need = true));
  (function loop(now) {
    requestAnimationFrame(loop);
    if (anim) { anim(now); need = true; }
    if (controls.update() || need) { renderer.render(scene, camera); need = false; }
  })(performance.now());
  return { scene, camera, controls };
}
