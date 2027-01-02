import { ADVERTISING } from '../skate-bases/advertising.mjs';
import React from 'react';
import { GameMode, StuntSpot } from '../types/game';
import { CHARACTERS } from '../character/characterModel';
import { Play, Gamepad2, Hammer, UserPlus } from 'lucide-react';

/**
 * TITLE / MAIN MENU — looks like a game, not a terminal (boss order
 * 2026-12-12, NO TEXT DUMPS). Big title, picture cards for modes,
 * visual character cards, spot cards. Words kept to names + one-liners.
 * Card art: public/menu/*.png (copied from shots/ at landing — see README).
 */

interface Props {
  gameMode: GameMode;
  onSelectMode: (m: GameMode) => void;
  characterId: string;
  onSelectCharacter: (id: string) => void;
  tint: string | null;
  onSelectTint: (hex: string | null) => void;
  spots: StuntSpot[];
  activeSpotId: string;
  onSelectSpot: (s: StuntSpot) => void;
  onDropIn: () => void;
  onHowToPlay: () => void;
  /** BUILD mode — optional until App wires it; card hides when absent. */
  onBuild?: () => void;
}

const MODE_CARDS: { id: GameMode; name: string; line: string; img: string; grad: string }[] = [
  { id: 'skateboard', name: 'SKATEBOARD', line: 'Ride it. Then bail on purpose.', img: 'menu/skateboard.png', grad: 'from-sky-600/70' },
  { id: 'foot', name: 'PARKOUR', line: 'Vaults, flips, big launches.', img: 'menu/parkour.png', grad: 'from-emerald-600/70' },
  { id: 'bikes', name: 'BIKES', line: 'Hop it. Flip it. Eat it.', img: 'menu/bikes.png', grad: 'from-amber-600/70' },
  { id: 'vehicle', name: 'VEHICLE', line: 'Bail out at speed.', img: 'menu/vehicle.png', grad: 'from-rose-600/70' },
  { id: 'pogo', name: 'POGO', line: 'Spring loaded. Lean wrong, eat it.', img: 'menu/parkour.png', grad: 'from-amber-600/70' },
  { id: 'unicycle', name: 'UNICYCLE', line: 'One wheel. Constant correction.', img: 'menu/bikes.png', grad: 'from-violet-600/70' },
];

const CHAR_ART: Record<string, { grad: string; img: string }> = {
  laura: { grad: 'from-cyan-500 to-blue-800', img: 'menu/laura.png' },
  karlach: { grad: 'from-rose-600 to-red-950', img: 'menu/karlach.png' },
};

const TINTS: { hex: string | null; bg: string }[] = [
  { hex: null, bg: 'linear-gradient(135deg,#fff 50%,#333 50%)' },
  { hex: '#e11d48', bg: '#e11d48' },
  { hex: '#38bdf8', bg: '#38bdf8' },
  { hex: '#f59e0b', bg: '#f59e0b' },
  { hex: '#8b5cf6', bg: '#8b5cf6' },
  { hex: '#22c55e', bg: '#22c55e' },
];

export const MainMenu: React.FC<Props> = (p) => (
  <div className="fixed inset-0 z-40 overflow-y-auto text-white select-none"
    style={{ background: 'radial-gradient(120% 90% at 50% 0%, #3b0a1e 0%, #14060d 55%, #000 100%)' }}>
    <div className="max-w-3xl mx-auto px-4 pt-8 pb-6">
      {/* Title treatment */}
      <div className="text-center">
        <div className="text-[11px] font-black tracking-[0.5em] text-amber-400">HALL OF MEAT</div>
        <h1 className="text-6xl md:text-7xl font-black italic leading-none tracking-tight -rotate-1
          drop-shadow-[0_4px_0_rgba(225,29,72,0.85),0_10px_24px_rgba(0,0,0,0.8)]">
          BREAK<span className="text-rose-500">BONES</span>
        </h1>
        <div className="mt-2 text-sm font-bold text-zinc-300">Bail big. Break bones. Run up the bill.</div>
        <div className="mt-1 text-[11px] font-black tracking-widest text-amber-300">{ADVERTISING.lines.title} · {ADVERTISING.channel} {ADVERTISING.handle}</div>
      </div>

      {/* Mode picture cards */}
      <div className="grid grid-cols-2 md:grid-cols-3 gap-2.5 mt-7">
        {MODE_CARDS.map((m) => (
          <button key={m.id} onClick={() => p.onSelectMode(m.id)}
            className={`relative h-32 md:h-40 rounded-2xl overflow-hidden text-left active:scale-[0.97] transition border-2
              ${p.gameMode === m.id ? 'border-rose-400 shadow-[0_0_24px_rgba(225,29,72,0.55)]' : 'border-white/10'}`}>
            <img src={m.img} alt="" className="absolute inset-0 w-full h-full object-cover"
              onError={(e) => { (e.target as HTMLImageElement).style.display = 'none'; }} />
            <div className={`absolute inset-0 bg-gradient-to-t ${m.grad} via-black/25 to-transparent`} />
            <div className="absolute bottom-0 left-0 right-0 p-2.5">
              <div className="font-black italic text-lg leading-none drop-shadow-[0_2px_3px_rgba(0,0,0,0.9)]">{m.name}</div>
              <div className="text-[11px] font-bold text-white/85 mt-1 leading-tight">{m.line}</div>
            </div>
            {p.gameMode === m.id && (
              <div className="absolute top-2 right-2 w-6 h-6 rounded-full bg-rose-500 flex items-center justify-center font-black text-sm">✓</div>
            )}
          </button>
        ))}
      </div>

      {/* Character showcase cards */}
      <div className="grid grid-cols-3 gap-2.5 mt-4">
        {CHARACTERS.map((c) => {
          const art = CHAR_ART[c.id] ?? { grad: 'from-zinc-600 to-zinc-900', img: '' };
          const sel = p.characterId === c.id;
          return (
            <button key={c.id} onClick={() => p.onSelectCharacter(c.id)}
              className={`relative h-36 md:h-44 rounded-2xl overflow-hidden text-left active:scale-[0.97] transition border-2 bg-gradient-to-b ${art.grad}
                ${sel ? 'border-cyan-300 shadow-[0_0_24px_rgba(56,189,248,0.5)]' : 'border-white/10'}`}>
              <img src={art.img} alt="" className="absolute inset-0 w-full h-full object-cover object-top"
                onError={(e) => { (e.target as HTMLImageElement).style.display = 'none'; }} />
              <div className="absolute inset-0 bg-gradient-to-t from-black/85 via-transparent to-transparent" />
              <div className="absolute bottom-0 left-0 right-0 p-2.5">
                <div className="font-black italic leading-tight drop-shadow-[0_2px_3px_rgba(0,0,0,0.9)]">{c.name}</div>
                <div className="text-[11px] font-black tracking-wider text-amber-300">{c.team.toUpperCase()}</div>
              </div>
              {sel && <div className="absolute top-2 right-2 w-6 h-6 rounded-full bg-cyan-400 text-black flex items-center justify-center font-black text-sm">✓</div>}
            </button>
          );
        })}
        {/* Creation slot — build your own (boss option, 2026-12-12) */}
        <div className="relative h-36 md:h-44 rounded-2xl overflow-hidden border-2 border-dashed border-white/25
          bg-gradient-to-b from-violet-600/60 to-purple-950 flex flex-col items-center justify-center gap-2">
          <UserPlus className="w-12 h-12 text-white/85" />
          <div className="text-center">
            <div className="font-black italic leading-tight">CREATE</div>
            <div className="text-[11px] font-black tracking-wider text-amber-300">BUILD YOUR OWN</div>
          </div>
        </div>
      </div>

      {/* Tint swatches — color dots, no words */}
      <div className="flex items-center justify-center gap-2.5 mt-3">
        {TINTS.map((t) => (
          <button key={String(t.hex)} aria-label="Outfit color" onClick={() => p.onSelectTint(t.hex)}
            className={`w-8 h-8 rounded-full border-2 active:scale-90 transition ${p.tint === t.hex ? 'border-white scale-110' : 'border-white/25'}`}
            style={{ background: t.bg }} />
        ))}
      </div>

      {/* Spot cards — name + height badge only */}
      <div className="flex gap-2.5 mt-5 overflow-x-auto pb-1 -mx-4 px-4">
        {p.spots.map((s) => (
          <button key={s.id} onClick={() => p.onSelectSpot(s)}
            className={`relative shrink-0 w-44 h-24 rounded-2xl overflow-hidden text-left active:scale-[0.97] transition border-2
              bg-gradient-to-br from-zinc-700 to-zinc-950 ${p.activeSpotId === s.id ? 'border-amber-300 shadow-[0_0_20px_rgba(245,158,11,0.45)]' : 'border-white/10'}`}>
            <div className="absolute top-2 right-2 px-2 py-0.5 rounded-full bg-black/60 text-amber-300 text-[11px] font-black">{s.heightMeters}m</div>
            <div className="absolute bottom-0 left-0 right-0 p-2.5">
              <div className="font-black italic leading-tight text-[15px]">{s.name}</div>
              <div className="text-[10px] font-black tracking-widest text-rose-400">{s.difficulty.toUpperCase()}</div>
            </div>
          </button>
        ))}
      </div>

      {/* Drop in + how to play */}
      <button onClick={p.onDropIn}
        className="w-full mt-6 py-4 rounded-2xl bg-rose-600 hover:bg-rose-500 font-black italic text-2xl tracking-wide
          shadow-[0_10px_30px_rgba(225,29,72,0.5)] active:scale-[0.98] transition flex items-center justify-center gap-2">
        <Play className="w-7 h-7 fill-current" /> DROP IN
      </button>
      {p.onBuild && (
        <button onClick={p.onBuild}
          className="relative w-full mt-2.5 h-24 rounded-2xl overflow-hidden text-left active:scale-[0.98] transition border-2 border-amber-300/60
            bg-gradient-to-br from-amber-500/80 via-orange-700/70 to-zinc-950 shadow-[0_10px_30px_rgba(245,158,11,0.35)]">
          <Hammer className="absolute -right-3 -bottom-4 w-28 h-28 text-white/15 rotate-12" />
          <div className="absolute bottom-0 left-0 right-0 p-3.5 flex items-end gap-2.5">
            <span className="w-11 h-11 rounded-xl bg-amber-400 text-black flex items-center justify-center shrink-0">
              <Hammer className="w-6 h-6" />
            </span>
            <span>
              <span className="block font-black italic text-2xl leading-none drop-shadow-[0_2px_3px_rgba(0,0,0,0.9)]">BUILD YOUR SPOT</span>
              <span className="block text-[11px] font-bold text-white/85 mt-1">Place it. Then bail off it.</span>
            </span>
          </div>
        </button>
      )}
      <button onClick={p.onHowToPlay}
        className="w-full mt-2.5 py-3 rounded-2xl bg-white/10 hover:bg-white/15 font-black text-base active:scale-[0.98] transition flex items-center justify-center gap-2">
        <Gamepad2 className="w-5 h-5" /> HOW TO PLAY
      </button>
    </div>
  </div>
);
