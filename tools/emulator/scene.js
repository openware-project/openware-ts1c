/* The station and the iron of the emulator's page (shell.html) in three dimensions: their shapes out of ts1c.mesh.gz
 * (mesh.py), the print on them, the light, the camera and the pointer. Nothing of the firmware is here: the page calls
 * show(), led(), key(), turn(), boost() and lift() to put on the model what happened, and the canvas tells it what the
 * pointer did with events of its own: `key` {which, down}, `turn` {clicks}, `boost` {down} and `iron`, a click on the
 * iron.
 *
 * Units are millimetres, the frame is the dock's: z = 0 the table and +Z up, +X towards the user, who sees +Y on the
 * right. The panel leans back 45 deg: u goes out of it, w up along it, y is the frame's. The iron's own frame has +X
 * along the body, 0 at the rear end and the tip at 192.6, and +Z on the BOOST key's side. */

import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import packed from './ts1c.mesh.gz';

const { Vector2, Vector3, Quaternion, Color, Mesh, Group } = THREE;

const PAGE = '#0c0d0f';                               // the page's background, which the table melts into
const TITLES = {
  a: 'Button A (key A)', b: 'Button B (key B)', knob: 'The encoder: wheel, drag, or the arrow keys',
  up: 'Turn up (arrow right or up)', down: 'Turn down (arrow left or down)', boost: 'BOOST: hold it',
  iron: 'The iron: click to take it out of the dock and to put it back',
};

const PANEL_U = 63.5;                                 // the panel's plane
const KNOB = { y: 9.62, w: -17.73, top: 7.46 };       // the knob's axis, along u, and its top over the panel's plane
const CLICK = THREE.MathUtils.degToRad(18);           // the knob's turn for one click
const IRON_R = 11.6;                                  // the iron's round body
const IRON_MIDDLE = 95;                               // the point of the iron that its flight carries, on its axis
const W = 128, H = 64, BAND_ROWS = 16;                // the display and its yellow rows
const LIT_BAND = [255, 220, 40], LIT_BODY = [70, 200, 255];       // the lit pixels as tools/screens.py paints them

const canvas = document.getElementById('scene');
const tell = (type, detail) => canvas.dispatchEvent(new CustomEvent(type, { detail }));

const renderer = new THREE.WebGLRenderer({ canvas, antialias: true, powerPreference: 'high-performance' });
renderer.toneMapping = THREE.NeutralToneMapping;
renderer.shadowMap.enabled = true;
renderer.shadowMap.autoUpdate = false;
renderer.setClearColor(PAGE);

const scene = new THREE.Scene();

/* ---- The print and the surfaces --------------------------------------------------------------------------------- */

/* A canvas `width` x `height` mm with its origin at (left, top), y up, for draw(ctx) in millimetres with y down. */
function drawn(left, top, width, height, perMm, draw) {
  const c = document.createElement('canvas');
  c.width = Math.round(width * perMm);
  c.height = Math.round(height * perMm);
  const ctx = c.getContext('2d');
  ctx.scale(perMm, perMm);
  ctx.translate(-left, top);
  draw(ctx);
  const texture = new THREE.CanvasTexture(c);
  texture.colorSpace = THREE.SRGBColorSpace;
  texture.anisotropy = renderer.capabilities.getMaxAnisotropy();
  return Object.assign(texture, { userData: { left, top, width, height } });
}

/* Miniware's wave over its name, 13 mm wide, in 1/100 mm round the pair's middle. */
const MARK = new Path2D('M-314-39L-212-216L-112-128L-32-220L41-156L-25-76L-72-108L-152-6L-250-100L-297-33Z'
  + 'M-19-60L41-140L59-128L3-46ZM65-170L98-218L115-204L83-158ZM19-28L148-222L238-136L301-190L319-172L215-20L106-103L38-10Z'
  + 'M-652 217L-637 82H-597L-575 142L-552 82H-512L-497 217H-537L-545 137L-567 200H-583L-604 137L-612 217Z'
  + 'M-442 82H-399V217H-442ZM-347 82H-307L-252 157V82H-215V217H-252L-309 140V217H-347ZM-160 82H-119V217H-160Z'
  + 'M-69 82H-29L-9 162L11 82H41L60 162L75 82H111L81 217H41L25 144L9 217H-32ZM143 217L198 82H238L293 217H253L244 190'
  + 'H191L183 217ZM218 127L203 162H233ZM338 217V82H413Q453 84 453 124Q453 156 425 166L468 217H421L388 174H376V217Z'
  + 'M376 114V142H400Q415 142 415 128T400 114ZM515 82H638V112H555V135H628V162H555V187H648V217H515Z');

function mark(ctx, x, y, scale, colour) {
  ctx.save();
  ctx.translate(x, y);
  ctx.scale(scale / 100, scale / 100);
  ctx.fillStyle = colour;
  ctx.fill(MARK, 'evenodd');
  ctx.restore();
}

/* A word with its middle at (x, y), its capitals `cap` mm high, stretched to `width` mm where that is given. */
function word(ctx, text, x, y, cap, width) {
  ctx.save();
  ctx.font = '100px "Helvetica Neue", Helvetica, Arial, sans-serif';
  const box = ctx.measureText(text);
  const high = ctx.measureText('T').actualBoundingBoxAscent;
  const wide = box.actualBoundingBoxRight + box.actualBoundingBoxLeft;
  ctx.translate(x, y);
  ctx.scale(width ? width / wide : cap / high, cap / high);
  ctx.fillText(text, (box.actualBoundingBoxLeft - box.actualBoundingBoxRight) / 2, high / 2);
  ctx.restore();
}

/* A tile of noise, `size` pixels a side, that joins up with itself: octaves of smoothed random values, 0..1. */
function noise(size, cells) {
  const out = new Float32Array(size * size);
  cells.forEach(([nx, ny, weight]) => {
    const grid = Float32Array.from({ length: nx * ny }, Math.random);
    for (let y = 0; y < size; y++) {
      for (let x = 0; x < size; x++) {
        const gx = x * nx / size, gy = y * ny / size, x0 = gx | 0, y0 = gy | 0;
        const fx = gx - x0, fy = gy - y0, x1 = (x0 + 1) % nx, y1 = (y0 + 1) % ny;
        const a = grid[y0 * nx + x0] * (1 - fx) + grid[y0 * nx + x1] * fx;
        const b = grid[y1 * nx + x0] * (1 - fx) + grid[y1 * nx + x1] * fx;
        out[y * size + x] += weight * (a * (1 - fy) + b * fy);
      }
    }
  });
  return out;
}

/* The noise as a texture whose tile is `mm` wide on a surface laid out in millimetres, its colours from low to high. */
function grain(size, mm, cells, low, high) {
  const values = noise(size, cells), a = new Color(low), b = new Color(high), c = new Color();
  const data = new Uint8Array(size * size * 4);
  values.forEach((v, i) => {
    c.lerpColors(a, b, v).convertLinearToSRGB();
    data.set([c.r * 255, c.g * 255, c.b * 255, 255], i * 4);
  });
  const texture = new THREE.DataTexture(data, size, size);
  texture.colorSpace = THREE.SRGBColorSpace;
  texture.wrapS = texture.wrapT = THREE.RepeatWrapping;
  texture.repeat.setScalar(1 / mm);
  texture.magFilter = THREE.LinearFilter;
  texture.minFilter = THREE.LinearMipmapLinearFilter;
  texture.generateMipmaps = true;
  texture.anisotropy = renderer.capabilities.getMaxAnisotropy();
  texture.needsUpdate = true;
  return texture;
}

const fine = grain(256, 9, [[128, 128, .7], [64, 64, .3]], '#000', '#fff');
const torn = grain(256, 24, [[8, 8, .3], [32, 32, .35], [96, 96, .35]], '#000', '#fff');
const plastic = (color, roughness, more) => new THREE.MeshStandardMaterial(
  { color, roughness, bumpMap: fine, bumpScale: .12, ...more });
const metal = (color, roughness, more) => new THREE.MeshPhysicalMaterial({ color, roughness, metalness: 1, ...more });

const KEY = '#232427';
const MATERIALS = {
  'dock-base': plastic('#1d1e20', .62),
  'dock-wedge': new THREE.MeshPhysicalMaterial({ color: '#3b3b3b', roughness: .42, metalness: .6, bumpMap: fine, bumpScale: .08 }),
  'dock-panel_glass': new THREE.MeshPhysicalMaterial({ color: '#050506', roughness: .04, specularIntensity: .4 }),
  'dock-panel_plate': metal('#dfe1e3', .34, {
    metalness: .55,
    anisotropy: .75, anisotropyRotation: Math.PI / 2,
    map: grain(512, 36, [[6, 512, .5], [16, 256, .5]], '#c2c2c2', '#fff'),
  }),
  'dock-button_a': plastic(KEY, .55),
  'dock-button_b': plastic(KEY, .55),
  'dock-knob': plastic('#141517', .3, { bumpScale: .03 }),
  'dock-contact_plus_y': metal('#d9a441', .25),
  'dock-pad_toe_plus_y': plastic('#0e0e0f', .9),
  'dock-usb_c_socket': metal('#b9bcbf', .3),
  'dock-sponge': new THREE.MeshStandardMaterial({
    map: grain(256, 40, [[5, 5, .3], [24, 24, .2], [96, 96, .5]], '#c2a06a', '#f6e8c8'),
    roughness: 1, bumpMap: torn, bumpScale: 1.6,
  }),
  'pen-shell': plastic('#17181a', .5),
  'pen-boost_key': plastic(KEY, .5),
  'pen-tip': metal('#ffffff', .24, { vertexColors: true }),
  'pen-cap': metal('#b9bbbe', .36, {
    anisotropy: .6, map: grain(512, 36, [[6, 512, .5], [16, 256, .5]], '#b4b4b4', '#fff'),
  }),
};
MATERIALS['dock-contact_minus_y'] = MATERIALS['dock-contact_plus_y'];
MATERIALS['dock-pad_toe_minus_y'] = MATERIALS['dock-pad_rear_plus_y'] = MATERIALS['dock-pad_rear_minus_y']
  = MATERIALS['dock-pad_toe_plus_y'];
MATERIALS['dock-tray_screw'] = MATERIALS['pen-usb_c_socket'] = MATERIALS['dock-usb_c_socket'];
MATERIALS['dock-sponge_tray'] = MATERIALS['dock-base'];
MATERIALS['pen-contact_plus_y'] = MATERIALS['pen-contact_minus_y'] = MATERIALS['dock-contact_plus_y'];

/* Texture coordinates in millimetres, every triangle laid out flat along that of `axes` which it faces: for the grains,
 * which have no place of their own on the surface. */
function layOut(geometry, axes) {
  const flat = geometry.toNonIndexed(), p = flat.attributes.position, uv = new Float32Array(p.count * 2);
  const a = new Vector3(), b = new Vector3(), c = new Vector3();
  for (let i = 0; i < p.count; i += 3) {
    a.fromBufferAttribute(p, i);
    b.fromBufferAttribute(p, i + 1).sub(a);
    c.fromBufferAttribute(p, i + 2).sub(a).cross(b).applyQuaternion(axes);
    const [x, y, z] = [c.x, c.y, c.z].map(Math.abs);
    for (let k = i; k < i + 3; k++) {
      const q = a.fromBufferAttribute(p, k).applyQuaternion(axes);
      uv.set(z >= x && z >= y ? [q.x, q.y] : y >= x ? [q.x, q.z] : [q.y, q.z], k * 2);
    }
  }
  flat.setAttribute('uv', new THREE.BufferAttribute(uv, 2));
  return flat;
}

/* The print `texture` on the triangles of `mesh` that face `side`: place(point) gives where on the drawing, in its
 * millimetres, a point of the surface is. The triangles are the surface's own, so the print follows it to the letter. */
function print(mesh, side, place, texture, material) {
  const p = mesh.geometry.attributes.position, n = mesh.geometry.attributes.normal;
  const { left, top, width, height } = texture.userData;
  const points = [], normals = [], uv = [], v = new Vector3();
  for (let i = 0; i < p.count; i += 3) {
    const corners = [i, i + 1, i + 2];
    if (corners.some((k) => v.fromBufferAttribute(n, k).dot(side) < .5)) continue;
    const at = corners.map((k) => place(v.fromBufferAttribute(p, k)));
    if (at.every((q) => q[0] < left) || at.every((q) => q[0] > left + width)
        || at.every((q) => q[1] > top) || at.every((q) => q[1] < top - height)) continue;
    corners.forEach((k, j) => {
      points.push(p.getX(k), p.getY(k), p.getZ(k));
      normals.push(n.getX(k), n.getY(k), n.getZ(k));
      uv.push((at[j][0] - left) / width, 1 - (top - at[j][1]) / height);
    });
  }
  const geometry = new THREE.BufferGeometry();
  geometry.setAttribute('position', new THREE.Float32BufferAttribute(points, 3));
  geometry.setAttribute('normal', new THREE.Float32BufferAttribute(normals, 3));
  geometry.setAttribute('uv', new THREE.Float32BufferAttribute(uv, 2));
  const layer = new Mesh(geometry, new THREE.MeshPhysicalMaterial(
    { map: texture, transparent: true, depthWrite: false, polygonOffset: true, polygonOffsetFactor: -1, polygonOffsetUnits: -2,
      ...material }));
  layer.receiveShadow = true;
  mesh.add(layer);
}

/* ---- The shapes -------------------------------------------------------------------------------------------------- */

const station = new Group(), iron = new Group();
const panel = new Group();                            // x = the frame's y, y = w, z = u over the panel's plane
const U = new Vector3(Math.SQRT1_2, 0, Math.SQRT1_2);
const along = (p) => (p.z - p.x) * Math.SQRT1_2;      // the w of a point of the frame
panel.quaternion.setFromRotationMatrix(new THREE.Matrix4().makeBasis(
  new Vector3(0, 1, 0), new Vector3(-Math.SQRT1_2, 0, Math.SQRT1_2), U));
panel.position.copy(U).multiplyScalar(PANEL_U);
station.add(panel);
scene.add(station, iron);

const parts = {};
const targets = [];                                   // what a pointer may meet; userData.kind says what it is

async function unpack() {
  const stream = new Blob([packed]).stream().pipeThrough(new DecompressionStream('gzip'));
  const bytes = await new Response(stream).arrayBuffer();
  const length = new Uint32Array(bytes, 0, 1)[0];
  const header = JSON.parse(new TextDecoder().decode(new Uint8Array(bytes, 4, length)));
  const vertices = header.parts.reduce((n, p) => n + p.vertices, 0);
  const indices = header.parts.reduce((n, p) => n + p.indices, 0);
  const positions = new Int16Array(bytes, 4 + length, vertices * 3);
  const triangles = new Uint16Array(bytes, positions.byteOffset + positions.byteLength, indices);
  const normals = new Int8Array(bytes, triangles.byteOffset + triangles.byteLength, vertices * 3);
  let v = 0, t = 0;

  header.parts.forEach((p) => {
    const shape = new THREE.BufferGeometry();
    shape.setAttribute('position', new THREE.BufferAttribute(
      Float32Array.from(positions.subarray(v * 3, (v + p.vertices) * 3), (q) => q * header.step), 3));
    shape.setAttribute('normal', new THREE.BufferAttribute(
      Float32Array.from(normals.subarray(v * 3, (v + p.vertices) * 3), (q) => q / 127), 3));
    shape.setIndex(new THREE.BufferAttribute(triangles.subarray(t, t + p.indices), 1));
    v += p.vertices;
    t += p.indices;
    const leant = !/^pen|base|pad|usb|tray|sponge/.test(p.name);
    const mesh = new Mesh(layOut(shape, leant ? panel.quaternion.clone().invert() : new Quaternion()), MATERIALS[p.name]);
    mesh.castShadow = mesh.receiveShadow = true;
    if (p.name.startsWith('pen-')) mesh.userData.kind = 'iron';
    (p.name.startsWith('pen-') ? iron : station).add(mesh);
    parts[p.name] = mesh;
    targets.push(mesh);
  });
  return header.docked;
}

/* An area that takes the pointer in place of the small part in it; it is never drawn. */
function touchArea(parent, kind, geometry, x, y, z) {
  const area = new Mesh(geometry);
  area.position.set(x, y, z);
  area.visible = false;
  area.userData.kind = kind;
  parent.add(area);
  targets.push(area);
}

/* The canvas of the display: every pixel SCALE texels a side, the last of them the gap to the next one, and the dark
 * stripe on the glass between the yellow rows 0..15 and the blue ones, about 0.8 of a row. */
const SCALE = 10;
const pixels = Object.assign(document.createElement('canvas'), { width: W, height: H }).getContext('2d');
const mask = Object.assign(document.createElement('canvas'), { width: W * SCALE, height: H * SCALE }).getContext('2d');
const glass = Object.assign(document.createElement('canvas'), { width: W * SCALE, height: H * SCALE }).getContext('2d');
const image = pixels.createImageData(W, H);
mask.fillStyle = 'rgba(0,0,0,.45)';
for (let x = 1; x <= W; x++) mask.fillRect(x * SCALE - 1, 0, 1, H * SCALE);
for (let y = 1; y <= H; y++) mask.fillRect(0, y * SCALE - 1, W * SCALE, 1);
mask.fillStyle = '#000';
mask.fillRect(0, (BAND_ROWS - .4) * SCALE, W * SCALE, .8 * SCALE);
glass.imageSmoothingEnabled = false;
glass.fillRect(0, 0, W * SCALE, H * SCALE);
const lit = new THREE.CanvasTexture(glass.canvas);
lit.colorSpace = THREE.SRGBColorSpace;
lit.anisotropy = renderer.capabilities.getMaxAnisotropy();

function dressStation() {
  const flat = (p) => [p.y, along(p)];

  print(parts['dock-panel_glass'], U, flat, drawn(-18.2, 28.2, 36.4, 35.2, 44, (ctx) => {
    ctx.fillStyle = '#17171b';
    ctx.beginPath();
    ctx.roundRect(-.3 - 12.15, -8.7 - 6.3, 24.3, 12.6, .3);
    ctx.fill();
    mark(ctx, 0, 1.7, 1, '#eceef0');
  }), { roughness: .04, specularIntensity: .4 });

  const screen = new Mesh(new THREE.PlaneGeometry(21.74, 10.86), new THREE.MeshBasicMaterial(
    { map: lit, blending: THREE.AdditiveBlending, transparent: true, depthWrite: false, toneMapped: false }));
  screen.position.set(0, 8.6, .02);
  screen.renderOrder = 1;
  panel.add(screen);

  print(parts['dock-panel_plate'], U, flat, drawn(-18.2, -6.9, 36.4, 22, 44, (ctx) => {
    ctx.fillStyle = ctx.strokeStyle = '#4b4d52';
    word(ctx, 'A', -7.85, 15.8, 2);
    word(ctx, 'B', -7.8, 24.9, 2);
    word(ctx, 'TS1C', 12.8, 26.1, 1.9, 7.2);
    word(ctx, '+', 12.15, 9.4, 2, 1.4);
    word(ctx, '\u2212', 2.25, 22.15, 2, 1.3);
    [[-112, -107, .35], [-98, -91, .4], [-86.5, -74.5, .45], [-70, -52.5, .6], [-48, -26, .8], [-23.6, 4.4, .95]]
      .forEach(([from, to, thick]) => {
        ctx.lineWidth = thick;
        ctx.beginPath();
        ctx.arc(KNOB.y, -KNOB.w, 7.7, (from - 90) * Math.PI / 180, (to - 90) * Math.PI / 180);
        ctx.stroke();
      });
  }), { roughness: .6 });

  [-1, 1].forEach((side) => {
    print(parts['dock-wedge'], new Vector3(0, side, 0), (p) => [-side * p.x, p.z],
      drawn(side < 0 ? -48 : -62, 66, 110, 56, 18, (ctx) => {
        ctx.strokeStyle = '#8f9296';
        ctx.lineWidth = .25;
        ctx.beginPath();
        [[62.7, 14], [29, 14], [33.3, 21.3], [-5.8, 21.3]].forEach(([u, w]) => {
          ctx.lineTo(-side * (u - w) * Math.SQRT1_2, -(u + w) * Math.SQRT1_2);
        });
        ctx.stroke();
        ctx.fillStyle = '#d6d8da';
        word(ctx, 'TS1C', -side * 43, -16.5, 3.2, 13);
      }), { roughness: .5 });
  });

  touchArea(panel, 'a', new THREE.BoxGeometry(11.5, 8.6, 2), -7.58, -12.15, .4);
  touchArea(panel, 'b', new THREE.BoxGeometry(11.5, 8.6, 2), -7.5, -21.05, .4);
  touchArea(panel, 'up', new THREE.BoxGeometry(10, 7.6, .4), 13, -8.4, 0);
  touchArea(panel, 'down', new THREE.BoxGeometry(6, 9, .4), 1.4, -24, 0);
  touchArea(panel, 'knob', new THREE.CylinderGeometry(5.6, 5.6, 7.6, 32).rotateX(Math.PI / 2), KNOB.y, KNOB.w, 3.8);
}

const lamp = new Mesh(new THREE.CircleGeometry(.8, 32), new THREE.MeshBasicMaterial({ toneMapped: false }));
const glow = new THREE.Sprite();

function dressIron() {
  const shell = parts['pen-shell'], up = new Vector3(0, 0, 1);
  const round = (p) => [-p.x, Math.atan2(-p.y, p.z) * IRON_R];

  print(shell, up, round, drawn(-32, 4, 20, 8, 44, (ctx) => {
    mark(ctx, -22.25, 0, 17.5 / 13, '#eceef0');
  }), { roughness: .5 });
  print(parts['pen-cap'], new Vector3(-1, 0, 0), (p) => [-p.y, p.z], drawn(-8, 4, 16, 8, 44, (ctx) => {
    mark(ctx, 0, 0, 12 / 13, '#6d7074');
  }), { metalness: 1, roughness: .45 });

  // The tip's steel: bright, browned by the heat towards the end, its working cone dark.
  const p = parts['pen-tip'].geometry.attributes.position, colours = [];
  const c = new Color();
  for (let i = 0; i < p.count; i++) {
    const x = p.getX(i);
    c.set(x > 183.5 ? '#4a4b4e' : x > 176 ? '#c3c4c6' : x > 165 ? '#a39a8e' : '#cfd1d4');
    colours.push(c.r, c.g, c.b);
  }
  parts['pen-tip'].geometry.setAttribute('color', new THREE.Float32BufferAttribute(colours, 3));

  // The holes round the tip's sleeve, a cone about an axis 0.9 deg off the body's.
  const holes = new THREE.InstancedMesh(new THREE.CircleGeometry(.65, 24), new THREE.MeshBasicMaterial(
    { color: '#050505', polygonOffset: true, polygonOffsetFactor: -2, polygonOffsetUnits: -8 }), 24);
  const spot = new THREE.Object3D();
  [[139.7, 5.09, -.19], [142.9, 4.57, -.19], [146.1, 3.98, -.12]].forEach(([x, r, slope], row) => {
    for (let k = 0; k < 8; k++) {
      const a = (k + row % 2 / 2) * Math.PI / 4, out = new Vector3(-slope, Math.cos(a), Math.sin(a));
      spot.position.set(x, r * Math.cos(a), .27 + (x - 133) * .0146 + r * Math.sin(a));
      spot.lookAt(out.add(spot.position));
      spot.updateMatrix();
      holes.setMatrixAt(row * 8 + k, spot.matrix);
    }
  });
  iron.add(holes);

  lamp.position.set(4.5, 0, 11.56);
  glow.material = new THREE.SpriteMaterial({
    map: drawn(-1, 1, 2, 2, 64, (ctx) => {
      const g = ctx.createRadialGradient(0, 0, 0, 0, 0, 1);
      g.addColorStop(0, 'rgba(93,255,143,.9)');
      g.addColorStop(.25, 'rgba(93,255,143,.32)');
      g.addColorStop(1, 'rgba(93,255,143,0)');
      ctx.fillStyle = g;
      ctx.fillRect(-1, -1, 2, 2);
    }),
    blending: THREE.AdditiveBlending, depthWrite: false, toneMapped: false,
  });
  glow.scale.setScalar(9);
  glow.position.set(4.5, 0, 12.4);
  iron.add(lamp, glow);

  touchArea(iron, 'boost', new THREE.BoxGeometry(15, 9, 4), 97.2, 0, 10);
}

/* ---- The light and the table --------------------------------------------------------------------------------------- */

/* The studio round the station, seen only in its reflections and as its soft light: a dark room with soft boxes. */
function studio() {
  const room = new THREE.Scene();
  room.background = new Color(.052, .052, .054);
  const box = (x, y, z, width, height, power) => {
    const light = new Mesh(new THREE.PlaneGeometry(width, height), new THREE.MeshBasicMaterial(
      { color: new Color(power, power, power), side: THREE.DoubleSide }));
    light.position.set(x, y, z);
    light.up.set(0, 0, 1);
    light.lookAt(0, 0, 0);
    room.add(light);
  };
  box(-7, 0, 8, 12, 3.5, 6);
  box(-1, -10, 3.5, 10, 4, 5);
  box(-1, 10, 3.5, 10, 4, 4);
  box(-10, 0, 2.5, 9, 4, 5);
  box(5, -8, 6, 1.5, 7, 9);
  box(5, 8, 6, 1.5, 7, 7);
  box(6, 0, 10, 10, 4, 1.2);
  box(10, 0, 1.5, 12, 3, 2.5);
  box(0, 0, -4, 16, 16, .55);
  const pmrem = new THREE.PMREMGenerator(renderer);
  scene.environment = pmrem.fromScene(room, .02).texture;
  Object.assign(MATERIALS['dock-panel_plate'], { envMap: scene.environment, envMapIntensity: 1.4 });
  pmrem.dispose();
}

/* The lamp over the user's left shoulder: a wide one, made of several small ones, whose shadows add up to a soft one that
 * widens away from what casts it. */
function lamps() {
  const middle = new Vector3(10, 10, 40), count = 9;
  for (let i = 0; i < count; i++) {
    const a = i / (count - 1) * Math.PI * 2, r = i === count - 1 ? 0 : 27;
    const light = new THREE.DirectionalLight('#fffaf3', 2.8 / count);
    light.position.set(60 + r * Math.cos(a), -150 + r * Math.sin(a), 330).add(middle);
    light.target.position.copy(middle);
    light.castShadow = true;
    light.shadow.mapSize.set(1024, 1024);
    light.shadow.radius = 10;
    light.shadow.bias = -.003;
    light.shadow.normalBias = 1;
    Object.assign(light.shadow.camera, { left: -170, right: 170, top: 170, bottom: -170, near: 60, far: 640 });
    scene.add(light, light.target);
  }
}

/* The table: a pool of light that fades into the page. */
function table() {
  const size = 320;
  const pool = drawn(-1, 1, 2, 2, 256, (ctx) => {
    const g = ctx.createRadialGradient(0, 0, 0, 0, 0, 1);
    for (let i = 0; i <= 16; i++) {
      const v = Math.round(255 * Math.pow(1 - Math.pow(i / 16, 2), 2));
      g.addColorStop(i / 16, `rgb(${v},${v},${v})`);
    }
    ctx.fillStyle = g;
    ctx.fillRect(-1, -1, 2, 2);
  });
  pool.colorSpace = THREE.NoColorSpace;
  const top = new Mesh(new THREE.PlaneGeometry(size, size), new THREE.MeshStandardMaterial(
    { color: '#4a4d53', roughness: .75, alphaMap: pool, transparent: true, depthWrite: false, dithering: true }));
  top.position.set(25, 5, -.05);
  top.receiveShadow = true;
  top.renderOrder = -2;
  scene.add(top);
}

/* The shade right under and round what stands on the table: how near above the table something is, seen from below and
 * blurred. */
const SHADE = 360;                                    // mm a side
const shadeCamera = new THREE.OrthographicCamera(SHADE / 2, -SHADE / 2, SHADE / 2, -SHADE / 2, 0, 30);
const shadeDepth = new THREE.ShaderMaterial({
  vertexShader: 'void main() { gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.); }',
  fragmentShader: 'void main() { float d = 1. - gl_FragCoord.z; gl_FragColor = vec4(d * d); }',
  side: THREE.DoubleSide,
});
const shadeBlur = new THREE.ShaderMaterial({
  uniforms: { map: { value: null }, step: { value: new Vector2() } },
  vertexShader: 'varying vec2 at; void main() { at = uv; gl_Position = vec4(position.xy, 0., 1.); }',
  fragmentShader: `uniform sampler2D map; uniform vec2 step; varying vec2 at;
    void main() {
      float sum = 0., all = 0.;
      for (int i = -12; i <= 12; i++) {
        float k = exp(-float(i * i) / 60.);
        sum += k * texture2D(map, at + step * float(i)).r;
        all += k;
      }
      gl_FragColor = vec4(sum / all);
    }`,
  depthTest: false, depthWrite: false,
});
const shadeA = new THREE.WebGLRenderTarget(512, 512), shadeB = new THREE.WebGLRenderTarget(512, 512, { depthBuffer: false });
const shadeQuad = new Mesh(new THREE.PlaneGeometry(2, 2), shadeBlur);
const shade = new Mesh(new THREE.PlaneGeometry(SHADE, SHADE), new THREE.ShaderMaterial({
  uniforms: { map: { value: shadeA.texture } },
  vertexShader: 'varying vec2 at; void main() { at = uv; gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.); }',
  fragmentShader: `uniform sampler2D map; varying vec2 at;
    void main() { gl_FragColor = vec4(0., 0., 0., min(texture2D(map, at).r * 1.15, .92)); }`,
  transparent: true, depthWrite: false,
}));
shade.position.set(10, 20, 0);
shade.renderOrder = -1;
shadeCamera.position.set(10, 20, 0);
shadeCamera.up.set(0, 1, 0);
shadeCamera.lookAt(10, 20, 1);                        // from below, its left and right swapped above to lie as from above

function castShade() {
  const hidden = scene.children.filter((o) => o !== station && o !== iron && o.visible);
  hidden.forEach((o) => { o.visible = false; });
  glow.visible = false;
  scene.overrideMaterial = shadeDepth;
  renderer.setRenderTarget(shadeA);
  renderer.setClearColor(0, 0);
  renderer.render(scene, shadeCamera);
  scene.overrideMaterial = null;
  hidden.forEach((o) => { o.visible = true; });
  glow.visible = ledOn;
  [[1, 0], [0, 1], [.45, 0], [0, .45]].forEach(([x, y], i) => {
    shadeBlur.uniforms.map.value = (i % 2 ? shadeB : shadeA).texture;
    shadeBlur.uniforms.step.value.set(x / 256, y / 256);
    renderer.setRenderTarget(i % 2 ? shadeA : shadeB);
    renderer.render(shadeQuad, shadeCamera);
  });
  renderer.setRenderTarget(null);
  renderer.setClearColor(PAGE);
}

/* ---- The camera and the iron's way --------------------------------------------------------------------------------- */

const CENTRE = new Vector3(38, 0, 47);                // what the camera turns about
const VIEW = new Vector3(Math.cos(.62), 0, Math.sin(.62));        // the first view: straight, so its rows stay rows

const camera = new THREE.PerspectiveCamera(13, 1, 60, 10000);
camera.up.set(0, 0, 1);
const controls = new OrbitControls(camera, canvas);
controls.target.copy(CENTRE);
controls.enableDamping = true;
controls.dampingFactor = .09;
controls.enablePan = false;
controls.maxPolarAngle = THREE.MathUtils.degToRad(89);

const dock = { at: new Vector3(), turn: new Quaternion() };       // the iron's middle and its turn, in the dock
let rest = null;                                      // and laid on the table: see lying()
const CLOSEST = [40, 0];                              // the pose there that takes the least room
let way = null;                                       // the middle's path from the one to the other
let straight = 0;                                     // the part of it along the iron's own axis
let near = 0;                                         // the distance the zoom counts from, as seen now: see stand()
let first = 0;                                        // and in the first view, with room for the iron next to the station
const ZOOM = [.3, 1.8];                               // the nearest and the farthest, in parts of `near`
const outline = { dock: [], pen: [], docked: [], laid: [] };      // points for reach(): of the station, and of the iron about its
                                                      // middle, in the dock and on the table

/* The iron out of the dock: on the table on the station's right, its tip towards the user at x = `tip`, `askew` degrees off
 * the station's own direction, turned so that the key and the LED look at the first view. The tip lies next to the station,
 * which is 22.3 mm wide to each side, or further out where the wide body, from 58 mm behind the tip on, has to clear it. */
function lying(tip, askew) {
  const a = THREE.MathUtils.degToRad(askew), x = new Vector3(Math.cos(a), -Math.sin(a), 0);
  const z = VIEW.clone().addScaledVector(x, -VIEW.dot(x)).normalize();
  const end = new Vector3(tip, Math.max(28, 23.5 + IRON_R + 58 * x.y), IRON_R + .05);
  const behind = (mm) => end.clone().addScaledVector(x, -mm);
  return {
    at: behind(192.6 - IRON_MIDDLE),
    turn: new Quaternion().setFromRotationMatrix(new THREE.Matrix4().makeBasis(x, new Vector3().crossVectors(z, x), z)),
    edges: [end, behind(58), behind(192.6)].map((p, i) => p.add(new Vector3(0, i ? IRON_R : 3, 0))),
  };
}

/* The station and the iron as clouds of points, one to every 4 mm. The sponge's tray is left out and may run out of
 * the first view at the bottom: nothing is done there, and the display gets larger for it. */
function trace() {
  Object.entries(parts).forEach(([name, mesh]) => {
    if (/tray|sponge/.test(name)) return;
    const p = mesh.geometry.attributes.position, pen = mesh.parent === iron, cloud = new Map();
    for (let i = 0; i < p.count; i++) {
      const v = new Vector3().fromBufferAttribute(p, i);
      if (pen) v.x -= IRON_MIDDLE;
      cloud.set(v.toArray().map((mm) => Math.round(mm / 4)).join(), v);
    }
    outline[pen ? 'pen' : 'dock'].push(...cloud.values());
  });
}

const posed = ({ at, turn }) => outline.pen.map((p) => p.clone().applyQuaternion(turn).add(at));

/* How much of the half of the frame's width the model may take: the right edge of the wide page's frame fades (shell.html). */
const sideways = () => camera.aspect > 1 ? .87 : .95;

/* The distance at which the station and the iron, `pen`, both by their points, just fit the frame, seen from the direction `from`. */
function reach(from, pen) {
  const right = new Vector3().crossVectors(camera.up, from).normalize(), up = new Vector3().crossVectors(from, right);
  const half = Math.tan(THREE.MathUtils.degToRad(camera.fov / 2)), high = half * .95, wide = half * camera.aspect * sideways();
  const v = new Vector3();
  let far = 0;
  for (const p of [...outline.dock, ...pen]) {
    v.copy(p).sub(CENTRE);
    far = Math.max(far, v.dot(from) + Math.max(Math.abs(v.dot(up)) / high, Math.abs(v.dot(right)) / wide));
  }
  return far;
}

/* Lays the iron as far askew as the frame of the first view, `front`, leaves room for. */
function layIron(front) {
  const v = new Vector3();
  const fits = (p) => { v.copy(p).project(front); return Math.abs(v.x) < sideways() && Math.abs(v.y) < .95; };
  rest = lying(...CLOSEST);
  for (let askew = 40; askew > 0; askew -= 2) {
    for (let tip = 104; tip > CLOSEST[0]; tip -= 8) {
      const pose = lying(tip, askew);
      if (pose.edges.every(fits)) { rest = pose; return; }
    }
  }
}

/* Puts the camera in the direction `from`, `zoom` times as far as the station and the iron need to fit the frame from there,
 * but never counting from nearer than the first view. On the iron's way the distance goes over from the one for the dock to
 * the one for the table, and the iron itself may leave the frame. What was zoomed in stays so. The zoom keeps a hair off its
 * limits: a distance rounded to just past one would have OrbitControls correct it and ask for a new frame for ever. */
function stand(from, zoom) {
  near = Math.max(first, THREE.MathUtils.lerp(reach(from, outline.docked), reach(from, outline.laid), smooth(now.flight)));
  controls.minDistance = near * ZOOM[0];
  controls.maxDistance = near * ZOOM[1];
  camera.position.copy(CENTRE).addScaledVector(from, near * THREE.MathUtils.clamp(zoom, ZOOM[0] + 1e-9, ZOOM[1] - 1e-9));
}

/* The way out of the dock: along the iron's axis till the tip is clear of the station, then over it down to the table. */
function planWay() {
  const out = new Vector3(-1, 0, 0).applyQuaternion(dock.turn);
  const clear = dock.at.clone().addScaledVector(out, 85);
  way = new THREE.CurvePath();
  way.add(new THREE.LineCurve3(dock.at, clear));
  way.add(new THREE.CubicBezierCurve3(clear, clear.clone().addScaledVector(out, 60),
    rest.at.clone().add(new Vector3(0, 45, 110)), rest.at));
  straight = 85 / way.getLength();
}

/* From 0 to 1 with a soft start and end; just before the end the rounding would go past 1, where the way has no point. */
const smooth = (t) => Math.min(1, t * t * t * (t * (6 * t - 15) + 10));

function placeIron(t) {
  const s = smooth(t);
  const turned = THREE.MathUtils.smoothstep(s, straight, .85);
  iron.quaternion.slerpQuaternions(dock.turn, rest.turn, turned);
  iron.position.set(-IRON_MIDDLE, 0, 0).applyQuaternion(iron.quaternion).add(way.getPointAt(s));
}

/* ---- What moves ---------------------------------------------------------------------------------------------------- */

const now = { a: 0, b: 0, boost: 0, knob: 0, flight: 0 };         // where everything stands
const goal = { ...now };                                          // and where it goes
let ledOn = false;

/* Brings everything nearer to its goal by `ms`; whether anything has moved. */
function move(ms) {
  const before = JSON.stringify(now);
  for (const k of ['a', 'b', 'boost', 'knob']) {
    now[k] += (goal[k] - now[k]) * (1 - Math.exp(-ms / (k === 'knob' ? 60 : 30)));
    if (Math.abs(goal[k] - now[k]) < .002) now[k] = goal[k];
  }
  now.flight += Math.max(-ms / 1300, Math.min(ms / 1300, goal.flight - now.flight));
  return JSON.stringify(now) !== before;
}

/* A key `down`, 0..1 of its `travel` in mm, against `out`, the way it stands out: the deeper, the less light its hole lets in. */
function sink(name, out, travel, down) {
  parts[name].position.copy(out).multiplyScalar(-travel * down);
  parts[name].material.color.set(KEY).multiplyScalar(1 - .65 * down);
}

function place() {
  sink('dock-button_a', U, 1.1, now.a);
  sink('dock-button_b', U, 1.1, now.b);
  sink('pen-boost_key', new Vector3(0, 0, 1), .8, now.boost);
  const knob = parts['dock-knob'], axis = panel.localToWorld(new Vector3(KNOB.y, KNOB.w, 0));
  knob.quaternion.setFromAxisAngle(U, -now.knob * CLICK);
  knob.position.copy(axis).sub(axis.clone().applyQuaternion(knob.quaternion));
  placeIron(now.flight);
}

let queued = false, last = 0;                         // whether a frame is asked for, and when the last one was drawn

function redraw() {
  if (queued || !near) return;                        // nothing is drawn before the first resize() has put all in the frame
  queued = true;
  requestAnimationFrame(draw);
}

function draw(time) {
  queued = false;
  const moved = move(Math.min(time - last, 40));
  last = time;
  if (moved) {
    place();
    renderer.shadowMap.needsUpdate = true;
    castShade();
    redraw();
  }
  controls.update();
  stand(camera.position.clone().sub(CENTRE).normalize(), controls.getDistance() / near);
  renderer.render(scene, camera);
}

function resize() {
  const zoom = near ? controls.getDistance() / near : 1;
  const from = near ? camera.position.clone().sub(CENTRE).normalize() : VIEW;
  const width = canvas.clientWidth, height = canvas.clientHeight;

  renderer.setPixelRatio(Math.min(window.devicePixelRatio, 2));
  renderer.setSize(width, height, false);
  camera.aspect = width / height;
  camera.updateProjectionMatrix();
  const front = camera.clone();
  first = reach(VIEW, [...outline.docked, ...lying(...CLOSEST).edges]);
  front.position.copy(CENTRE).addScaledVector(VIEW, first);
  front.lookAt(CENTRE);
  front.updateMatrixWorld();
  layIron(front);
  outline.laid = posed(rest);
  planWay();
  place();
  stand(from, zoom);
  renderer.shadowMap.needsUpdate = true;
  castShade();
  controls.update();
  renderer.render(scene, camera);
}

/* ---- The pointer --------------------------------------------------------------------------------------------------- */

const ray = new THREE.Raycaster();
const held = new Map();                               // the pointers that hold a control, by id: what they hold
let tap = null;                                       // a press that is a click unless it moves

function aim(e) {
  const r = canvas.getBoundingClientRect();
  ray.setFromCamera(new Vector2((e.clientX - r.left) / r.width * 2 - 1, 1 - (e.clientY - r.top) / r.height * 2), camera);
}

/* What is under the pointer: the kind of the nearest thing there. */
function under(e) {
  aim(e);
  const hit = ray.intersectObjects(targets, false)[0];
  return hit && hit.object.userData.kind;
}

/* The angle of the pointer round the knob's axis in the plane of its top, which a finger follows from any side, clockwise. */
function around(e) {
  const face = new THREE.Plane().setFromNormalAndCoplanarPoint(U, panel.localToWorld(new Vector3(KNOB.y, KNOB.w, KNOB.top)));
  const p = new Vector3();
  aim(e);
  if (!ray.ray.intersectPlane(face, p)) return null;
  panel.worldToLocal(p);
  return Math.atan2(KNOB.w - p.y, p.x - KNOB.y);
}

function hint(e) {
  const kind = under(e);
  canvas.title = TITLES[kind] || '';
  canvas.style.cursor = kind === 'knob' ? 'grab' : kind ? 'pointer' : '';
}

const press = {
  a: (down) => tell('key', { which: 0, down }),
  b: (down) => tell('key', { which: 1, down }),
  boost: (down) => tell('boost', { down }),
  knob: (down) => { canvas.style.cursor = down ? 'grabbing' : 'grab'; },
};
const click = {
  iron: () => tell('iron'),
  up: () => tell('turn', { clicks: 1 }),
  down: () => tell('turn', { clicks: -1 }),
};

/* These listeners take the events in the capture phase, before those of OrbitControls on the same canvas: a pointer that
 * holds a control stops here, every other one turns the view. */
canvas.addEventListener('pointerdown', (e) => {
  const kind = under(e);
  const first = e.isPrimary && held.size === 0 && tap === null;
  tap = null;
  if (e.button !== 0) return;
  if (first && click[kind]) tap = { id: e.pointerId, x: e.clientX, y: e.clientY, kind };
  if (!press[kind]) return;
  e.stopImmediatePropagation();
  e.preventDefault();
  canvas.setPointerCapture(e.pointerId);
  held.set(e.pointerId, { kind, at: around(e), owed: 0 });
  press[kind](true);
}, true);

canvas.addEventListener('pointermove', (e) => {
  const hold = held.get(e.pointerId);
  if (hold) {
    e.stopImmediatePropagation();
    const at = hold.kind === 'knob' ? around(e) : null;
    if (at === null) return;
    hold.owed += Math.atan2(Math.sin(at - hold.at), Math.cos(at - hold.at));      // clockwise is up
    hold.at = at;
    const clicks = Math.trunc(hold.owed / CLICK);
    hold.owed -= clicks * CLICK;
    if (clicks) tell('turn', { clicks });
  } else if (tap && tap.id === e.pointerId) {
    if (Math.hypot(e.clientX - tap.x, e.clientY - tap.y) > (e.pointerType === 'mouse' ? 4 : 10)) tap = null;
  } else if (e.buttons === 0) {
    hint(e);
  }
}, true);

['pointerup', 'pointercancel', 'lostpointercapture'].forEach((type) => canvas.addEventListener(type, (e) => {
  const hold = held.get(e.pointerId);
  if (hold) {
    if (type !== 'lostpointercapture') e.stopImmediatePropagation();
    held.delete(e.pointerId);
    press[hold.kind](false);
  } else if (tap && tap.id === e.pointerId) {
    if (type === 'pointerup') click[tap.kind]();
    tap = null;
  }
}, true));

let wheel = 0;                                        // the wheel's travel not yet a click, in pixels
canvas.addEventListener('wheel', (e) => {
  if (under(e) !== 'knob') return;
  e.stopImmediatePropagation();
  e.preventDefault();
  const d = e.deltaY;
  if (e.deltaMode !== 0 || Math.abs(d) >= 50) {       // a mouse wheel's notch, in lines or pages or in pixels: one click
    wheel = 0;
    if (d) tell('turn', { clicks: d < 0 ? 1 : -1 });
    return;
  }
  wheel += d;                                         // a touchpad: a click every 50 pixels
  const n = Math.trunc(wheel / 50);
  wheel -= n * 50;
  if (n) tell('turn', { clicks: -n });
}, { capture: true, passive: false });

/* ---- For the page -------------------------------------------------------------------------------------------------- */

/* The display out of its memory, `ram`, a byte for 8 rows of a column: lit pixels yellow in the band and blue below, all
 * dark with the display off and a little dimmer at a low contrast, 0..255. */
export function show(ram, on, contrast) {
  const k = .75 + .25 * contrast / 255;
  for (let y = 0, o = 0; y < H; y++) {
    const colour = y < BAND_ROWS ? LIT_BAND : LIT_BODY;
    for (let x = 0; x < W; x++, o += 4) {
      const bright = on && ram[(y >> 3) * W + x] >> (y & 7) & 1 ? k : 0;
      image.data.set([colour[0] * bright, colour[1] * bright, colour[2] * bright, 255], o);
    }
  }
  pixels.putImageData(image, 0, 0);
  glass.drawImage(pixels.canvas, 0, 0, W * SCALE, H * SCALE);
  glass.drawImage(mask.canvas, 0, 0);
  lit.needsUpdate = true;
  redraw();
}

/* The LED in the iron's tail. */
export function led(on) {
  ledOn = on;
  lamp.material.color.set(on ? '#5dff8f' : '#27382d');
  glow.visible = on;
  redraw();
}

/* The buttons A (0) and B (1) and the iron's own, down or up. */
export function key(which, down) {
  goal[which ? 'b' : 'a'] = down ? 1 : 0;
  redraw();
}

export function boost(down) {
  goal.boost = down ? 1 : 0;
  redraw();
}

export function turn(clicks) {
  goal.knob += clicks;
  redraw();
}

/* The iron out of the dock, or back into it. */
export function lift(out) {
  goal.flight = out ? 1 : 0;
  redraw();
}

unpack().then((docked) => {
  dock.turn.fromArray(docked[1]);
  dock.at.set(IRON_MIDDLE, 0, 0).applyQuaternion(dock.turn).add(new Vector3().fromArray(docked[0]));
  dressStation();
  dressIron();
  led(ledOn);
  studio();
  lamps();
  table();
  scene.add(shade);
  trace();
  outline.docked = posed(dock);
  controls.addEventListener('change', redraw);
  new ResizeObserver(resize).observe(canvas);
});
