import React, { useEffect, useRef, useState } from 'react';
import { MeatSnapshot } from '../game/meatScoring';
import { ADVERTISING } from '../skate-bases/advertising.mjs';

/**
 * LIVE HALL OF MEAT CARD — boss order 2026-12-14 (NO TEXT DUMPS).
 * Compact corner card shown only while a bail is scoring: hospital-bill
 * headline, the four bucket bars, the keep-falling combo bar, pose hold
 * progress + registered pips, and a mini X-ray body whose bone dots go
 * grey -> yellow (bruised) -> red (broken). Pointer-events-none and
 * anchored top-left under LT, so it never blocks the stick or buttons.
 */

export interface MeatCardProps {
  snap: MeatSnapshot;
  bones: { id: string; damage: number; isBroken: boolean }[];
}

/** The 13 INITIAL_BONES ids mapped onto a front-facing mini figure
 *  (viewBox 0 0 60 112; figure's left is viewer's right, X-ray style). */
const BONE_DOTS: { id: string; x: number; y: number; r: number }[] = [
  { id: 'skull', x: 30, y: 9, r: 4.2 },
  { id: 'cervical', x: 30, y: 19, r: 2.6 },
  { id: 'ribcage', x: 30, y: 30, r: 4 },
  { id: 'spine', x: 30, y: 43, r: 3.2 },
  { id: 'pelvis', x: 30, y: 55, r: 3.8 },
  { id: 'l_clavicle', x: 41, y: 25, r: 3 },
  { id: 'l_radius', x: 50, y: 48, r: 2.8 },
  { id: 'r_clavicle', x: 19, y: 25, r: 3 },
  { id: 'r_radius', x: 10, y: 48, r: 2.8 },
  { id: 'l_femur', x: 37, y: 71, r: 3.4 },
  { id: 'l_tibia', x: 38, y: 93, r: 3 },
  { id: 'r_femur', x: 23, y: 71, r: 3.4 },
  { id: 'r_tibia', x: 22, y: 93, r: 3 },
];

const BUCKETS: { key: 'points' | 'bodyDamage' | 'style' | 'objects'; label: string; bar: string }[] = [
  { key: 'points', label: 'POINTS', bar: 'bg-sky-400' },
  { key: 'bodyDamage', label: 'BODY', bar: 'bg-rose-500' },
  { key: 'style', label: 'STYLE', bar: 'bg-amber-400' },
  { key: 'objects', label: 'OBJECTS', bar: 'bg-emerald-400' },
];

const pretty = (id: string) => id.replace(/_/g, ' ').toUpperCase();

export const MeatCard: React.FC<MeatCardProps> = ({ snap, bones }) => {
  const prevBroken = useRef(snap.brokenCount);
  const [breakPulse, setBreakPulse] = useState(false);

  // Red edge pulse the moment a new bone breaks.
  useEffect(() => {
    if (snap.brokenCount > prevBroken.current) {
      setBreakPulse(true);
      const t = window.setTimeout(() => setBreakPulse(false), 700);
      prevBroken.current = snap.brokenCount;
      return () => window.clearTimeout(t);
    }
    prevBroken.current = snap.brokenCount;
  }, [snap.brokenCount]);

  if (!snap.active) return null;

  const boneById = new Map(bones.map((b) => [b.id, b]));
  const maxBucket = Math.max(
    1,
    snap.buckets.points,
    snap.buckets.bodyDamage,
    snap.buckets.style,
    snap.buckets.objects,
  );
  const comboFrac = snap.comboMax > 0 ? Math.max(0, Math.min(1, snap.comboLeft / snap.comboMax)) : 0;
  const comboLow = snap.comboLeft > 0 && snap.comboLeft < 1.5;
  const comboDead = snap.comboLeft <= 0;

  // Pose hold ring geometry.
  const RING_R = 9;
  const RING_C = 2 * Math.PI * RING_R;

  return (
    <div
      className={`absolute left-3 top-16 z-30 w-[216px] pointer-events-none select-none font-sans
        rounded-2xl border-2 bg-black/70 backdrop-blur-sm px-3 py-2.5 text-white
        transition-shadow duration-200
        ${breakPulse
          ? 'border-rose-500 shadow-[0_0_28px_rgba(225,29,72,0.95)]'
          : 'border-rose-500/50 shadow-[0_8px_24px_rgba(0,0,0,0.6)]'}`}
    >
      {/* Flash banner (pose / gesture / break), keyed so it re-pops */}
      <div className="h-6 flex items-center justify-center overflow-hidden">
        {snap.flash && (
          <span
            key={snap.flash.n}
            className="text-sm font-black italic tracking-tight uppercase text-white
              drop-shadow-[0_2px_0_rgba(225,29,72,0.9),0_4px_10px_rgba(0,0,0,0.7)] -rotate-2"
          >
            {snap.flash.text}
          </span>
        )}
      </div>

      {/* Hospital bill headline + total / multiplier */}
      <div className="flex items-end justify-between gap-2">
        <div>
          <div className="text-[9px] font-black tracking-[0.22em] text-rose-300">
            HOSPITAL BILL{snap.brokenCount > 0 ? ` · ${snap.brokenCount}🦴` : ''}
          </div>
          <div className="text-[26px] leading-none font-black tabular-nums text-emerald-300 drop-shadow-[0_2px_3px_rgba(0,0,0,0.9)]">
            ${snap.bill.toLocaleString()}
          </div>
          <div className="text-[8px] font-bold text-zinc-400">{ADVERTISING.lines.hospitalBill}</div>
        </div>
        <div className="text-right">
          <div className="text-base leading-none font-black tabular-nums">
            {snap.total.toLocaleString()}
          </div>
          <div className="text-[10px] font-black text-rose-400 tabular-nums">
            PTS · {snap.multiplier.toFixed(2).replace(/0$/, '')}x
          </div>
        </div>
      </div>

      <div className="mt-2 flex gap-2.5">
        {/* Four bucket bars */}
        <div className="flex-1 flex flex-col justify-center gap-1.5">
          {BUCKETS.map(({ key, label, bar }) => (
            <div key={key}>
              <div className="flex justify-between text-[9px] font-black tracking-widest">
                <span className="text-white/80">{label}</span>
                <span className="tabular-nums">{snap.buckets[key].toLocaleString()}</span>
              </div>
              <div className="h-2 rounded-full bg-white/15 overflow-hidden">
                <div
                  className={`h-full rounded-full ${bar} transition-[width] duration-150`}
                  style={{ width: `${Math.round((snap.buckets[key] / maxBucket) * 100)}%` }}
                />
              </div>
            </div>
          ))}
        </div>

        {/* Mini X-ray body */}
        <svg viewBox="0 0 60 112" className="w-[46px] h-[86px] shrink-0" aria-label="X-ray">
          {/* figure outline */}
          <g stroke="rgba(255,255,255,0.35)" strokeWidth="2.4" strokeLinecap="round" fill="none">
            <circle cx="30" cy="9" r="7" />
            <path d="M30 16 L30 55" />
            <path d="M19 25 L11 47 M41 25 L49 47" />
            <path d="M30 55 L23 70 L22 102 M30 55 L37 70 L38 102" />
          </g>
          {BONE_DOTS.map((d) => {
            const b = boneById.get(d.id);
            const fill = b?.isBroken ? '#ef4444' : (b?.damage ?? 0) >= 20 ? '#facc15' : '#71717a';
            return (
              <circle
                key={d.id}
                cx={d.x}
                cy={d.y}
                r={b?.isBroken ? d.r + 0.9 : d.r}
                fill={fill}
                stroke="rgba(0,0,0,0.55)"
                strokeWidth="0.7"
                style={b?.isBroken ? { filter: 'drop-shadow(0 0 3px rgba(239,68,68,0.95))' } : undefined}
              >
                <title>{d.id}</title>
              </circle>
            );
          })}
        </svg>
      </div>

      {/* Keep-falling combo bar */}
      <div className="mt-2">
        <div className="flex justify-between text-[9px] font-black tracking-widest">
          <span className={comboLow || comboDead ? 'text-rose-400' : 'text-cyan-300'}>
            KEEP FALLING
          </span>
          <span className="tabular-nums text-white/80">
            {snap.comboLeft > 0 ? `${snap.comboLeft.toFixed(1)}s` : '—'}
          </span>
        </div>
        <div className={`h-2.5 rounded-full bg-white/15 overflow-hidden ${comboLow ? 'animate-pulse' : ''}`}>
          <div
            className={`h-full rounded-full transition-[width] duration-100
              ${comboLow ? 'bg-rose-500' : 'bg-cyan-400'}`}
            style={{ width: `${Math.round(comboFrac * 100)}%` }}
          />
        </div>
      </div>

      {/* Pose hold ring + name + registered pips (+ live gesture) */}
      <div className="mt-2 flex items-center gap-2">
        <svg viewBox="0 0 24 24" className="w-6 h-6 shrink-0 -rotate-90">
          <circle cx="12" cy="12" r={RING_R} fill="none" stroke="rgba(255,255,255,0.18)" strokeWidth="3" />
          <circle
            cx="12"
            cy="12"
            r={RING_R}
            fill="none"
            stroke={snap.poseProgress >= 1 ? '#f59e0b' : '#fbbf24'}
            strokeWidth="3"
            strokeLinecap="round"
            strokeDasharray={RING_C}
            strokeDashoffset={RING_C * (1 - Math.max(0, Math.min(1, snap.poseProgress)))}
          />
        </svg>
        <div className="min-w-0 flex-1">
          <div className="text-[11px] font-black uppercase tracking-wide truncate leading-tight">
            {snap.poseName !== 'none' ? pretty(snap.poseName) : 'NO POSE'}
            {snap.gestureName !== 'none' && (
              <span className="text-amber-300"> · {pretty(snap.gestureName)}</span>
            )}
          </div>
          <div className="flex gap-1 mt-0.5" title={snap.registeredPoses.map(pretty).join(', ')}>
            {snap.registeredPoses.length === 0 ? (
              <span className="w-2 h-2 rounded-full border border-white/35" />
            ) : (
              snap.registeredPoses.map((pose) => (
                <span key={pose} className="w-2 h-2 rounded-full bg-amber-400 shadow-[0_0_5px_rgba(245,158,11,0.9)]" />
              ))
            )}
          </div>
        </div>
      </div>
    </div>
  );
};
