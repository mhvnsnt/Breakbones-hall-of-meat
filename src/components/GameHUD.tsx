import React, { useRef, useState, useCallback } from 'react';
import { VehicleType, RagdollPose, GrabType, GameMode } from '../types/game';
import { Pause, Camera, RotateCcw, Hammer } from 'lucide-react';
import { MEAT_GESTURES } from '../game/meatScoring';

/**
 * REAL GAME HUD — boss order 2026-12-12 (NO TEXT DUMPS).
 * Left: floating analog thumbstick (appears where the thumb lands).
 * Right: A/B/X/Y face buttons in a diamond, colored like a real pad.
 * Top corners: LT / RT shoulder pills. Pause + camera icons top-center.
 * Buttons are CONTEXT-SENSITIVE (mode + grounded/airborne/bailed) like
 * Skate — the letter stays, the job changes; a tiny icon under the letter
 * hints the current job. No word-buttons, no move lists on screen.
 * Full move explanations live in How To Play (menu), nowhere else.
 */

export interface GameHUDProps {
  vehicle: VehicleType;
  isBailed: boolean;
  isAirborne: boolean;
  onBail: () => void;
  currentPose: RagdollPose;
  onSetPose: (pose: RagdollPose) => void;
  onJump: () => void;
  onSprintToggle: (sprint: boolean) => void;
  onRespawn: () => void;
  onOpenXRay: () => void;
  brokenBonesCount: number;
  hospitalBill: number;
  score: number;
  speed: number;
  multiplier: number;
  isSlowMo: boolean;
  onToggleSlowMo: () => void;
  onMoveInput: (x: number, y: number) => void;
  grab: GrabType;
  onSetGrab: (g: GrabType) => void;
  muscleTension: number;
  onSetMuscleTension: (t: number) => void;
  onFlip: (kind: string) => void;
  onTaunt: () => void;
  onLedgeGrab: () => void;
  onPause: () => void;
  gameMode: GameMode;
  // --- Hall of Meat / build layer (all optional: existing App compiles) ---
  /** LT becomes HELD slow-mo (down/up) when provided; toggle otherwise. */
  onSlowMoHold?: (down: boolean) => void;
  /** Bailed body is touching the ground: A becomes push-off. */
  isContact?: boolean;
  /** Push-off action for A while bailed + contact (else A stays flip). */
  onPushOff?: () => void;
  /** RT tap while bailed cycles gestures through this (else muscle cycle). */
  onGesture?: (name: string) => void;
  /** Hammer BUILD button in the top-center row when provided. */
  onBuild?: () => void;
  // Wave 2 (Muse Fringe): live mode/trick/balance/charge + vehicle pills
  wave2Hud?: any;
  onSelectVehicle?: (v: VehicleType) => void;
}

const POSES: { id: RagdollPose; name: string }[] = [
  { id: 'spread_eagle', name: 'Spread Eagle' },
  { id: 'cannonball', name: 'Cannonball' },
  { id: 'torpedo', name: 'Torpedo' },
  { id: 'judo_kick', name: 'Judo Kick' },
  { id: 'superman', name: 'Superman' },
  { id: 'coffin', name: 'Coffin' },
  { id: 'starfish', name: 'Starfish' },
  { id: 'tuck', name: 'Tuck' },
  { id: 'scarecrow', name: 'Scarecrow' },
  { id: 'daffy', name: 'Daffy' },
  { id: 'layout', name: 'Layout' },
  { id: 'praying_mantis', name: 'Praying Mantis' },
  { id: 'back_scratcher', name: 'Back Scratcher' },
];
const GRABS: { id: GrabType; name: string }[] = [
  { id: 'indy', name: 'Indy' },
  { id: 'melon', name: 'Melon' },
  { id: 'method', name: 'Method' },
  { id: 'stalefish', name: 'Stalefish' },
  { id: 'tail_grab', name: 'Tail Grab' },
  { id: 'nose_grab', name: 'Nose Grab' },
];
const FLIPS = ['frontflip', 'backflip', 'sideflip', 'barrel_roll', 'cork'];

type Ctx = 'ground' | 'air' | 'bailed';

export const GameHUD: React.FC<GameHUDProps> = (p) => {
  const ctx: Ctx = p.isBailed ? 'bailed' : p.isAirborne ? 'air' : 'ground';
  const [flash, setFlash] = useState<string>('');
  const flashTimer = useRef<number>(0);
  const showFlash = (t: string) => {
    setFlash(t);
    window.clearTimeout(flashTimer.current);
    flashTimer.current = window.setTimeout(() => setFlash(''), 1100);
  };

  const cyclePose = (dir: 1 | -1) => {
    const i = POSES.findIndex((x) => x.id === p.currentPose);
    const next = POSES[(i + dir + POSES.length) % POSES.length];
    p.onSetPose(next.id);
    showFlash(next.name);
  };
  const cycleGrab = () => {
    const i = GRABS.findIndex((x) => x.id === p.grab);
    const next = GRABS[(i + 1) % GRABS.length];
    p.onSetGrab(next.id);
    showFlash(next.name);
  };
  const gestureIdx = useRef(0);
  const cycleGesture = () => {
    const name = MEAT_GESTURES[gestureIdx.current++ % MEAT_GESTURES.length];
    p.onGesture?.(name);
    showFlash(name.replace('_', ' ').toUpperCase());
  };
  const flipIdx = useRef(0);
  const cycleFlip = () => {
    const f = FLIPS[flipIdx.current++ % FLIPS.length];
    p.onFlip(f);
    showFlash(f.replace('_', ' ').toUpperCase());
  };
  // Bike air grabs cycle one-hand → seat → tire (bike lane signal kinds;
  // GameCanvas routes them to ragdoll.setBikeGrab while riding airborne).
  const BIKE_GRABS = [
    { kind: 'bike_grab_one_hand', name: 'One Hand' },
    { kind: 'bike_grab_seat', name: 'Seat Grab' },
    { kind: 'bike_grab_tire', name: 'Tire Grab' },
  ];
  const bikeGrabIdx = useRef(0);
  const cycleBikeGrab = () => {
    const g = BIKE_GRABS[bikeGrabIdx.current++ % BIKE_GRABS.length];
    p.onFlip(g.kind);
    showFlash(g.name);
  };

  // ---- Context map: what each face button DOES right now ----
  // A = primary (jump family) · B = bail / get up · X/Y = style (grab/pose/flip/taunt)
  const actions: Record<'A' | 'B' | 'X' | 'Y', { icon: string; run: () => void }> = (() => {
    if (ctx === 'bailed') return {
      A: p.isContact && p.onPushOff
        ? { icon: '⤴', run: () => { p.onPushOff?.(); showFlash('PUSH OFF'); } } // push-off
        : { icon: '↻', run: cycleFlip },               // flip
      B: { icon: '▲', run: p.onRespawn },               // get up / reset
      X: { icon: '◀', run: () => cyclePose(-1) },       // pose prev
      Y: { icon: '▶', run: () => cyclePose(1) },        // pose next
    };
    if (ctx === 'air') {
      // On the bike: X = bike grab cycle, Y = flip (bike lane map);
      // pose cycling stays on the bailed context.
      if (p.gameMode === 'bikes') return {
        A: { icon: '↻', run: cycleFlip },
        B: { icon: '✸', run: p.onBail },
        X: { icon: '✋', run: cycleBikeGrab },
        Y: { icon: '↻', run: cycleFlip },
      };
      return {
        A: { icon: '↻', run: cycleFlip },
        B: { icon: '✸', run: p.onBail },
        X: { icon: '✋', run: p.gameMode === 'foot' ? p.onLedgeGrab : cycleGrab },
        Y: { icon: '▶', run: () => cyclePose(1) },
      };
    }
    // grounded, per mode
    switch (p.gameMode) {
      case 'vehicle': return {
        A: { icon: '⤴', run: p.onBail },                // bail out
        B: { icon: '✸', run: p.onBail },
        X: { icon: '📣', run: p.onTaunt },
        Y: { icon: '◉', run: p.onOpenXRay },
      };
      case 'bikes': return {
        A: { icon: '⤴', run: p.onJump },                // bunny hop
        B: { icon: '✸', run: p.onBail },
        X: { icon: '🙌', run: p.onTaunt },               // grabs are air-only
        Y: { icon: '🙌', run: p.onTaunt },
      };
      case 'pogo': return {
        A: { icon: '⤴', run: p.onJump },                // charge bounce (hold)
        B: { icon: '✸', run: p.onBail },
        X: { icon: '🙌', run: p.onTaunt },
        Y: { icon: '🙌', run: p.onTaunt },
      };
      case 'unicycle': return {
        A: { icon: '⤴', run: p.onJump },                // hop
        B: { icon: '✸', run: p.onBail },
        X: { icon: '🙌', run: p.onTaunt },
        Y: { icon: '🙌', run: p.onTaunt },
      };
      case 'foot': return {
        A: { icon: '⤴', run: p.onJump },                // jump / vault
        B: { icon: '✸', run: p.onBail },
        X: { icon: '🤸', run: () => p.onFlip('gainer') },
        Y: { icon: '🙌', run: p.onTaunt },
      };
      default: return { // skateboard
        A: { icon: '⤴', run: p.onJump },                // ollie
        B: { icon: '✸', run: p.onBail },
        X: { icon: '✋', run: cycleGrab },
        Y: { icon: '🙌', run: p.onTaunt },
      };
    }
  })();

  // ---- Floating analog stick (left half) ----
  const stickZone = useRef<HTMLDivElement>(null);
  const stickId = useRef<number | null>(null);
  const [stick, setStick] = useState<{ ox: number; oy: number; dx: number; dy: number } | null>(null);
  const R = 52; // stick radius px

  const stickDown = (e: React.PointerEvent) => {
    if (stickId.current !== null) return;
    stickId.current = e.pointerId;
    (e.target as HTMLElement).setPointerCapture(e.pointerId);
    setStick({ ox: e.clientX, oy: e.clientY, dx: 0, dy: 0 });
  };
  const stickMove = (e: React.PointerEvent) => {
    if (e.pointerId !== stickId.current || !stick) return;
    let dx = e.clientX - stick.ox;
    let dy = e.clientY - stick.oy;
    const d = Math.hypot(dx, dy);
    if (d > R) { dx = (dx / d) * R; dy = (dy / d) * R; }
    setStick({ ...stick, dx, dy });
    p.onMoveInput(dx / R, -dy / R);
  };
  const stickUp = (e: React.PointerEvent) => {
    if (e.pointerId !== stickId.current) return;
    stickId.current = null;
    setStick(null);
    p.onMoveInput(0, 0);
  };

  const press = useCallback((fn: () => void) => (e: React.PointerEvent) => {
    e.preventDefault();
    fn();
  }, []);

  const faceBtn = (
    letter: 'A' | 'B' | 'X' | 'Y',
    pos: string,
    colors: string,
  ) => (
    <button
      aria-label={letter}
      onPointerDown={press(actions[letter].run)}
      className={`absolute ${pos} w-16 h-16 md:w-[72px] md:h-[72px] rounded-full border-2 ${colors}
        shadow-[0_6px_18px_rgba(0,0,0,0.55),inset_0_2px_6px_rgba(255,255,255,0.35),inset_0_-6px_10px_rgba(0,0,0,0.45)]
        active:scale-90 transition-transform touch-none flex flex-col items-center justify-center leading-none`}
    >
      <span className="text-2xl font-black text-white drop-shadow-[0_2px_2px_rgba(0,0,0,0.6)]">{letter}</span>
      <span className="text-[11px] mt-0.5 opacity-90">{actions[letter].icon}</span>
    </button>
  );

  return (
    <div className="absolute inset-0 z-20 select-none overflow-hidden pointer-events-none font-sans">
      {/* LT / RT shoulder pills */}
      <button
        onPointerDown={press(() => (p.onSlowMoHold ? p.onSlowMoHold(true) : p.onToggleSlowMo()))}
        onPointerUp={() => p.onSlowMoHold?.(false)}
        onPointerLeave={() => p.onSlowMoHold?.(false)}
        onPointerCancel={() => p.onSlowMoHold?.(false)}
        className={`pointer-events-auto absolute top-3 left-3 px-5 py-2.5 rounded-t-2xl rounded-b-md border-2 font-black text-sm tracking-widest touch-none active:scale-95 transition
          ${p.isSlowMo ? 'bg-cyan-400 border-cyan-200 text-black' : 'bg-zinc-900/70 border-zinc-500/60 text-zinc-100 backdrop-blur-sm'}`}
      >LT</button>
      <button
        onPointerDown={press(() => {
          if (ctx === 'ground') return; // RT hold = sprint, handled below
          if (ctx === 'bailed' && p.onGesture) { cycleGesture(); return; }
          const next = p.muscleTension >= 0.95 ? 0 : p.muscleTension >= 0.45 ? 1 : 0.5;
          p.onSetMuscleTension(next);
          showFlash(next === 0 ? 'LIMP' : next === 1 ? 'STIFF' : 'LOOSE');
        })}
        onPointerUp={() => { if (ctx === 'ground') p.onSprintToggle(false); }}
        onPointerLeave={() => { if (ctx === 'ground') p.onSprintToggle(false); }}
        onPointerDownCapture={() => { if (ctx === 'ground') p.onSprintToggle(true); }}
        className="pointer-events-auto absolute top-3 right-3 px-5 py-2.5 rounded-t-2xl rounded-b-md border-2 border-zinc-500/60 bg-zinc-900/70 text-zinc-100 font-black text-sm tracking-widest backdrop-blur-sm touch-none active:scale-95 transition"
      >RT</button>

      {/* Pause / camera / reset icons — top center, tiny */}
      <div className="absolute top-3 left-1/2 -translate-x-1/2 flex gap-2 pointer-events-auto">
        <button onPointerDown={press(p.onPause)} aria-label="Pause"
          className="w-10 h-10 rounded-full bg-black/45 border border-white/25 text-white flex items-center justify-center backdrop-blur-sm active:scale-90 touch-none">
          <Pause className="w-5 h-5" />
        </button>
        <button onPointerDown={press(p.onRespawn)} aria-label="Reset"
          className="w-10 h-10 rounded-full bg-black/45 border border-white/25 text-white flex items-center justify-center backdrop-blur-sm active:scale-90 touch-none">
          <RotateCcw className="w-5 h-5" />
        </button>
        <button onPointerDown={press(p.onOpenXRay)} aria-label="X-Ray"
          className="w-10 h-10 rounded-full bg-black/45 border border-white/25 text-white flex items-center justify-center backdrop-blur-sm active:scale-90 touch-none">
          <Camera className="w-5 h-5" />
        </button>
        {p.onBuild && (
          <button onPointerDown={press(p.onBuild)} aria-label="Build"
            className="w-10 h-10 rounded-full bg-amber-500/80 border border-amber-200/70 text-white flex items-center justify-center backdrop-blur-sm active:scale-90 touch-none">
            <Hammer className="w-5 h-5" />
          </button>
        )}
      </div>

      {/* Score / bill — small, game-styled, top-right under RT */}
      <div className="absolute top-16 right-3 text-right pointer-events-auto" onPointerDown={press(p.onOpenXRay)}>
        <div className="text-[10px] font-black tracking-[0.2em] text-rose-300 drop-shadow-[0_1px_2px_rgba(0,0,0,0.9)]">
          HOSPITAL BILL{p.brokenBonesCount > 0 ? ` · ${p.brokenBonesCount}🦴` : ''}
        </div>
        <div className="text-2xl font-black tabular-nums text-emerald-300 drop-shadow-[0_2px_3px_rgba(0,0,0,0.9)] leading-none">
          ${p.hospitalBill.toLocaleString()}
        </div>
        <div className="text-xs font-black tabular-nums text-white/90 drop-shadow-[0_1px_2px_rgba(0,0,0,0.9)]">
          {p.score.toLocaleString()} PTS
          {p.multiplier > 1 && <span className="text-rose-400"> · {p.multiplier.toFixed(1)}x</span>}
        </div>
        <div className="text-[11px] font-bold tabular-nums text-white/70 drop-shadow-[0_1px_2px_rgba(0,0,0,0.9)]">
          {Math.round(p.speed * 3.6)} km/h
        </div>
      </div>

      {/* Wave 2 strip: mode, trick/combo, balance + charge meters */}
      {p.wave2Hud && (
        <div className="absolute top-16 left-3 pointer-events-none">
          <div className="text-[10px] font-black tracking-[0.2em] text-cyan-300 drop-shadow-[0_1px_2px_rgba(0,0,0,0.9)]">
            {p.wave2Hud.label} · CAM {String(p.wave2Hud.cameraMode).toUpperCase()}
          </div>
          {p.wave2Hud.trick && (
            <div className="text-lg font-black italic text-white drop-shadow-[0_2px_0_rgba(225,29,72,0.9)] uppercase leading-none">
              {p.wave2Hud.trick}
              {p.wave2Hud.comboPoints > 0 && <span className="text-amber-300 text-sm"> +{p.wave2Hud.comboPoints}</span>}
            </div>
          )}
          <div className="mt-1 w-28 h-1.5 rounded bg-white/20 overflow-hidden">
            <div className="h-full bg-emerald-400 transition-all"
              style={{ width: `${Math.round((p.wave2Hud.compression ?? 0) * 100)}%` }} />
          </div>
          {p.wave2Hud.nearMiss && (
            <div className="text-sm font-black italic text-amber-300 uppercase">{p.wave2Hud.nearMiss}</div>
          )}
          {p.wave2Hud.theater && (
            <div className="text-[10px] font-bold tracking-wider text-fuchsia-300">{p.wave2Hud.theater}</div>
          )}
          <div className="mt-1 relative w-28 h-1.5 rounded bg-white/20">
            <div className="absolute top-[-2px] w-2 h-2.5 rounded bg-rose-400"
              style={{ left: `${Math.round(50 + Math.max(-1, Math.min(1, p.wave2Hud.balance ?? 0)) * 46)}%` }} />
            <div className="absolute left-1/2 top-0 w-px h-full bg-white/60" />
          </div>
        </div>
      )}
      {/* Wave 2 vehicle pills: switch ride without leaving the game */}
      {p.onSelectVehicle && (
        <div className="absolute left-3 top-[42%] flex flex-col gap-1.5 pointer-events-auto">
          {([
            ['skateboard', '🛹'], ['foot', '🏃'], ['bmx', '🚲'],
            ['pogo', '🌀'], ['unicycle', '🎪'], ['cart', '🚗'],
          ] as [VehicleType, string][]).map(([v, icon]) => (
            <button key={v} aria-label={v}
              onPointerDown={press(() => p.onSelectVehicle?.(v))}
              className={`w-10 h-10 rounded-full border-2 text-base flex items-center justify-center backdrop-blur-sm active:scale-90 touch-none
                ${p.vehicle === v ? 'bg-rose-600/90 border-rose-200' : 'bg-black/45 border-white/25'}`}>
              {icon}
            </button>
          ))}
        </div>
      )}

      {/* Trick / pose flash — center, brief, like a real game popup */}
      {flash && (
        <div className="absolute top-[22%] left-1/2 -translate-x-1/2 -rotate-2 pointer-events-none">
          <span className="text-3xl md:text-4xl font-black italic tracking-tight text-white drop-shadow-[0_3px_0_rgba(225,29,72,0.9),0_6px_14px_rgba(0,0,0,0.7)] uppercase">
            {flash}
          </span>
        </div>
      )}

      {/* Left floating stick zone */}
      <div
        ref={stickZone}
        onPointerDown={stickDown}
        onPointerMove={stickMove}
        onPointerUp={stickUp}
        onPointerCancel={stickUp}
        className="pointer-events-auto absolute left-0 bottom-0 w-[45%] h-[62%] touch-none"
      >
        {/* resting ghost ring */}
        {!stick && (
          <div className="absolute left-8 bottom-10 w-[104px] h-[104px] rounded-full border-2 border-white/25 bg-black/25 backdrop-blur-[2px] flex items-center justify-center">
            <div className="w-11 h-11 rounded-full bg-white/20 border border-white/40" />
          </div>
        )}
        {stick && (
          <>
            <div
              className="absolute w-[104px] h-[104px] rounded-full border-2 border-white/50 bg-black/30"
              style={{ left: stick.ox - 52, top: stick.oy - 52, position: 'fixed' }}
            />
            <div
              className="absolute w-12 h-12 rounded-full bg-gradient-to-br from-zinc-200 to-zinc-500 border-2 border-white shadow-[0_6px_14px_rgba(0,0,0,0.6)]"
              style={{ left: stick.ox + stick.dx - 24, top: stick.oy + stick.dy - 24, position: 'fixed' }}
            />
          </>
        )}
      </div>

      {/* Right face-button diamond: Y top · X left · B right · A bottom */}
      <div className="pointer-events-auto absolute right-4 bottom-6 w-[196px] h-[196px]">
        {faceBtn('Y', 'left-1/2 -translate-x-1/2 top-0', 'bg-amber-500/85 border-amber-200/80')}
        {faceBtn('X', 'left-0 top-1/2 -translate-y-1/2', 'bg-sky-600/85 border-sky-300/80')}
        {faceBtn('B', 'right-0 top-1/2 -translate-y-1/2', 'bg-rose-600/90 border-rose-300/80')}
        {faceBtn('A', 'left-1/2 -translate-x-1/2 bottom-0', 'bg-emerald-600/90 border-emerald-300/80')}
      </div>
    </div>
  );
};
