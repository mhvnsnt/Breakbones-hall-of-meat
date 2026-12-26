import React, { useState } from 'react';
import { GameMode } from '../types/game';
import { X, Hammer, Bone, Hand, Timer, Sparkles } from 'lucide-react';

/**
 * HOW TO PLAY — Skate style (boss order 2026-12-12).
 * A pad diagram with short lines per mode. This is the ONLY place
 * controls are explained; the HUD itself carries no word lists.
 */

const MODES: { id: GameMode; label: string }[] = [
  { id: 'skateboard', label: '🛹 Skate' },
  { id: 'foot', label: '🏃 Parkour' },
  { id: 'bikes', label: '🚲 Bikes' },
  { id: 'vehicle', label: '🚗 Vehicle' },
  { id: 'pogo', label: '🌀 Pogo' },
  { id: 'unicycle', label: '🎪 Unicycle' },
];

type Row = { btn: string; color: string; ground: string; air: string };
const ROWS: Record<GameMode, Row[]> = {
  skateboard: [
    { btn: 'A', color: 'bg-emerald-600', ground: 'Hold/release: charged ollie · W push', air: 'J/K/L kickflip/heelflip/shove-it' },
    { btn: 'B', color: 'bg-rose-600', ground: 'BAIL!', air: 'BAIL!' },
    { btn: 'X', color: 'bg-sky-600', ground: 'Grab', air: 'Grab' },
    { btn: 'Y', color: 'bg-amber-500', ground: 'Taunt', air: 'Pose' },
  ],
  foot: [
    { btn: 'A', color: 'bg-emerald-600', ground: 'Jump / Vault · sprint-land = breakfall roll', air: 'Wall-kick near walls · Flip' },
    { btn: 'B', color: 'bg-rose-600', ground: 'BAIL!', air: 'BAIL!' },
    { btn: 'X', color: 'bg-sky-600', ground: 'Gainer', air: 'Grab Ledge' },
    { btn: 'Y', color: 'bg-amber-500', ground: 'Taunt', air: 'Pose' },
  ],
  bikes: [
    { btn: 'A', color: 'bg-emerald-600', ground: 'Bunny Hop', air: 'Flip' },
    { btn: 'B', color: 'bg-rose-600', ground: 'BAIL!', air: 'BAIL!' },
    { btn: 'X', color: 'bg-sky-600', ground: 'Taunt', air: 'Grab' },
    { btn: 'Y', color: 'bg-amber-500', ground: 'Taunt', air: 'Flip' },
  ],
  vehicle: [
    { btn: 'A', color: 'bg-emerald-600', ground: 'Bail Out!', air: 'Flip' },
    { btn: 'B', color: 'bg-rose-600', ground: 'BAIL!', air: 'BAIL!' },
    { btn: 'X', color: 'bg-sky-600', ground: 'Horn / Taunt', air: 'Pose' },
    { btn: 'Y', color: 'bg-amber-500', ground: 'X-Ray', air: 'Pose' },
  ],
  pogo: [
    { btn: 'A', color: 'bg-emerald-600', ground: 'Hold: charge bounce', air: 'Lean / steer' },
    { btn: 'B', color: 'bg-rose-600', ground: 'BAIL!', air: 'BAIL!' },
    { btn: 'X', color: 'bg-sky-600', ground: 'Taunt', air: 'Pose' },
    { btn: 'Y', color: 'bg-amber-500', ground: 'Taunt', air: 'Pose' },
  ],
  unicycle: [
    { btn: 'A', color: 'bg-emerald-600', ground: 'Hop', air: 'Balance!' },
    { btn: 'B', color: 'bg-rose-600', ground: 'BAIL!', air: 'BAIL!' },
    { btn: 'X', color: 'bg-sky-600', ground: 'Taunt', air: 'Pose' },
    { btn: 'Y', color: 'bg-amber-500', ground: 'Taunt', air: 'Pose' },
  ],
};

export const HowToPlay: React.FC<{ onClose: () => void; initialMode?: GameMode }> = ({ onClose, initialMode = 'skateboard' }) => {
  const [mode, setMode] = useState<GameMode>(initialMode);
  return (
    <div className="fixed inset-0 z-50 bg-black/85 backdrop-blur-md flex items-center justify-center p-3 select-none">
      <div className="w-full max-w-lg rounded-3xl bg-zinc-950/95 border border-white/10 shadow-2xl p-5 text-white">
        <div className="flex items-center justify-between">
          <h2 className="text-2xl font-black italic tracking-tight">HOW TO <span className="text-rose-500">PLAY</span></h2>
          <button onClick={onClose} aria-label="Close" className="w-9 h-9 rounded-full bg-white/10 flex items-center justify-center active:scale-90">
            <X className="w-5 h-5" />
          </button>
        </div>

        <div className="flex gap-1.5 mt-4">
          {MODES.map((m) => (
            <button key={m.id} onClick={() => setMode(m.id)}
              className={`flex-1 py-2 rounded-xl font-black text-sm active:scale-95 transition ${mode === m.id ? 'bg-rose-600 text-white' : 'bg-white/10 text-zinc-300'}`}>
              {m.label}
            </button>
          ))}
        </div>

        {/* Pad diagram */}
        <div className="flex items-center justify-between mt-5 px-1">
          <div className="flex flex-col items-center gap-1.5">
            <div className="px-4 py-1.5 rounded-t-xl rounded-b bg-zinc-800 border border-zinc-600 font-black text-xs">LT</div>
            <div className="text-[11px] text-zinc-400 font-bold">Slow-Mo</div>
            <div className="mt-2 w-20 h-20 rounded-full border-2 border-zinc-600 bg-zinc-900 flex items-center justify-center">
              <div className="w-9 h-9 rounded-full bg-gradient-to-br from-zinc-200 to-zinc-500 border border-white" />
            </div>
            <div className="text-[11px] text-zinc-400 font-bold">Move / Steer</div>
            <div className="text-[11px] text-zinc-500 font-bold">in air: body steer</div>
          </div>

          <div className="relative w-[150px] h-[150px] shrink-0">
            <div className="absolute left-1/2 -translate-x-1/2 top-0 w-12 h-12 rounded-full bg-amber-500 border-2 border-amber-200 flex items-center justify-center font-black text-lg shadow-lg">Y</div>
            <div className="absolute left-0 top-1/2 -translate-y-1/2 w-12 h-12 rounded-full bg-sky-600 border-2 border-sky-300 flex items-center justify-center font-black text-lg shadow-lg">X</div>
            <div className="absolute right-0 top-1/2 -translate-y-1/2 w-12 h-12 rounded-full bg-rose-600 border-2 border-rose-300 flex items-center justify-center font-black text-lg shadow-lg">B</div>
            <div className="absolute left-1/2 -translate-x-1/2 bottom-0 w-12 h-12 rounded-full bg-emerald-600 border-2 border-emerald-300 flex items-center justify-center font-black text-lg shadow-lg">A</div>
          </div>

          <div className="flex flex-col items-center gap-1.5">
            <div className="px-4 py-1.5 rounded-t-xl rounded-b bg-zinc-800 border border-zinc-600 font-black text-xs">RT</div>
            <div className="text-[11px] text-zinc-400 font-bold">Hold: Sprint</div>
            <div className="text-[11px] text-zinc-500 font-bold text-center">in air: limp ↔ stiff</div>
          </div>
        </div>

        {/* Short lines only */}
        <div className="mt-5 space-y-1.5">
          {ROWS[mode].map((r) => (
            <div key={r.btn} className="flex items-center gap-3 bg-white/5 rounded-xl px-3 py-2">
              <span className={`w-8 h-8 rounded-full ${r.color} flex items-center justify-center font-black shrink-0`}>{r.btn}</span>
              <span className="font-bold text-sm flex-1">{r.ground}</span>
              <span className="text-zinc-500 text-xs font-bold">AIR</span>
              <span className="font-bold text-sm text-zinc-300 w-24 text-right">{r.air}</span>
            </div>
          ))}
        </div>

        {/* Bail + build moves — icon rows, same short-line style */}
        <div className="mt-3 space-y-1.5">
          {[
            { icon: <Hammer className="w-4 h-4 text-amber-400" />, chip: 'BUILD', label: 'Place pieces · generate · play-test' },
            { icon: <Bone className="w-4 h-4 text-rose-400" />, chip: 'MEAT', label: 'Points · Damage · Style · Objects — keep falling, keep combo' },
            { icon: <Hand className="w-4 h-4 text-emerald-400" />, chip: 'A', label: 'Push off the ground while bailed' },
            { icon: <Timer className="w-4 h-4 text-sky-400" />, chip: 'LT', label: 'Hold: slow-mo' },
            { icon: <Sparkles className="w-4 h-4 text-violet-400" />, chip: 'RT', label: 'Gestures while bailed' },
          ].map((r) => (
            <div key={r.chip} className="flex items-center gap-3 bg-white/5 rounded-xl px-3 py-2">
              <span className="w-8 h-8 rounded-full bg-zinc-800 border border-zinc-600 flex items-center justify-center shrink-0">{r.icon}</span>
              <span className="font-black text-xs tracking-wider w-12 shrink-0">{r.chip}</span>
              <span className="font-bold text-sm text-zinc-300">{r.label}</span>
            </div>
          ))}
        </div>

        <p className="mt-4 text-center text-sm font-bold text-zinc-300">
          Bail big. Hold a pose through the crash. <span className="text-emerald-400">Bigger bill = bigger score.</span>
        </p>
        <p className="mt-1 text-center text-[11px] text-zinc-500 font-bold">Keyboard: WASD move · hold Space charge ollie · J/K/L tricks · O skate P pogo U unicycle Y parkour · N camera · B bail · 1–0 poses</p>
      </div>
    </div>
  );
};
