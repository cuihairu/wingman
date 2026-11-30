#!/usr/bin/env node
/**
 * Generate a minimal replayable Guacamole session recording sample (.mjs, written to the
 * recordings/ volume).
 *
 * Recording format = a raw Guacamole protocol instruction stream (server-to-client
 * direction, no extra wrapper). Frames are delimited by `sync,<millisecond timestamp>;`
 * instructions (verified with guacamole-common-js 1.5.0 SessionRecording: non-sync
 * instructions accumulate, sync closes one frame, and playback position uses the first
 * frame's timestamp as the origin). The picture uses size/rect/cfill instructions to draw
 * a moving color band — enough to verify playback and seeking by eye.
 *
 * Purpose: the compose stack mounts the recordings/ directory into guacd (/recordings),
 * and the server's WINGMAN_RECORDING_DIR points at the same directory for listing via
 * /api/remote/recordings; dropping in a sample means the playback panel has a real entry
 * to play once the local stack starts (previously the directory was always empty and the
 * playback feature had no data to verify against). See the dashboard RemoteRecordingPlayer
 * for the in-browser playback entry point (design §16 "Playback").
 *
 * Usage: node gen-sample-recording.js [--frames 12] [--gap 400] [--out recordings/sample-session.mjs]
 */
'use strict';

const fs = require('node:fs');
const path = require('node:path');

function parseArgs(argv) {
  const out = { frames: 12, gap: 400, out: path.join(__dirname, 'recordings', 'sample-session.mjs') };
  for (let i = 0; i < argv.length; i++) {
    const key = argv[i];
    if (key === '--frames') out.frames = parseInt(argv[++i], 10);
    else if (key === '--gap') out.gap = parseInt(argv[++i], 10);
    else if (key === '--out') out.out = path.resolve(argv[++i]);
    else {
      console.error('unknown argument: %s (supports --frames/--gap/--out)', key);
      process.exit(2);
    }
  }
  if (!(out.frames >= 1) || !(out.gap >= 1)) {
    console.error('--frames/--gap must be positive integers');
    process.exit(2);
  }
  return out;
}

/** One Guacamole instruction: elements are encoded as "length.content", comma-separated, terminated by a semicolon */
function instruction(opcode, args) {
  const head = `${opcode.length}.${opcode}`;
  const tail = args.map((a) => `,${String(a).length}.${String(a)}`).join('');
  return `${head}${tail};`;
}

// 1280x720 picture: dark background plus a band near the bottom that moves with each
// frame (cycles through colors so progress is obvious by eye)
const WIDTH = 1280;
const HEIGHT = 720;
// Non-zero timestamp baseline: SessionRecording.isPlaying() tests !!startVideoTimestamp
// for truthiness, so a first frame with timestamp=0 would still show "not playing" after
// play() (real recordings have non-zero guacd epoch-millisecond sync timestamps; position
// math is insensitive to the baseline — playback position always subtracts the first
// frame's timestamp)
const TIMESTAMP_BASE = 1000;
const PALETTE = [
  [66, 133, 244],
  [219, 68, 55],
  [244, 180, 0],
  [15, 157, 88],
  [123, 31, 162],
  [0, 172, 193],
];

function frame(k, frames, gap) {
  const parts = [];
  if (k === 0) {
    parts.push(instruction('size', [0, WIDTH, HEIGHT]));
  }
  // Full refresh: rect defines the path, cfill fills it (mask 0xC = SRC, overwrite)
  parts.push(instruction('rect', [0, 0, 0, WIDTH, HEIGHT]));
  parts.push(instruction('cfill', [0xc, 0, 0x1e, 0x24, 0x30, 0xff]));
  // Moving color band
  const bandWidth = 96;
  const x = Math.round((k / (frames - 1)) * (WIDTH - bandWidth - 8)) + 4;
  const [r, g, b] = PALETTE[k % PALETTE.length];
  parts.push(instruction('rect', [0, x, HEIGHT - 80, bandWidth, 60]));
  parts.push(instruction('cfill', [0xc, 0, r, g, b, 0xff]));
  // sync closes the frame: timestamp = baseline + frame index * gap (absolute
  // milliseconds; relative to the first frame during playback)
  parts.push(instruction('sync', [TIMESTAMP_BASE + k * gap]));
  return parts.join('');
}

function main() {
  const { frames, gap, out } = parseArgs(process.argv.slice(2));
  const body = Array.from({ length: frames }, (_, k) => frame(k, frames, gap)).join('');
  fs.mkdirSync(path.dirname(out), { recursive: true });
  fs.writeFileSync(out, body, 'utf8');
  const duration = ((frames - 1) * gap) / 1000;
  console.log('generated %s (%d frames, %s seconds, %d bytes)', out, frames, duration.toFixed(1), body.length);
}

main();
