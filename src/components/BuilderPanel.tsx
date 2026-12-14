import React, { useRef } from 'react';
import {
  Play, X, RotateCw, ChevronsUp, ChevronsDown, Plus, Minus, Copy,
  Trash2, Share2, Download, Upload, Eraser, Building2, Landmark, Route,
} from 'lucide-react';
import { PieceType, SpotLayout, PIECE_DEFS, PIECE_TYPES } from '../game/spotData';

/**
 * BUILDER PANEL — picture-card build tray (boss order 2026-12-14:
 * Spawn-style self-building, NO TEXT DUMPS). Glyph cards for pieces,
 * theme cards that generate a whole spot, icon buttons for everything
 * else. Words are names only.
 *
 * The root is pointer-events-none so the canvas stays draggable between
 * the bars; every control re-enables pointer events.
 */

interface Props {
  layout: SpotLayout;
  placing: PieceType | null;
  selectedId: string | null;
  onPickPiece: (t: PieceType | null) => void;
  onGenerate: (theme: 'rooftops' | 'plaza' | 'highway') => void;
  onClear: () => void;
  onRotate: () => void;
  onRaise: (dir: 1 | -1) => void;
  onScale: (dir: 1 | -1) => void;
  onDuplicate: () => void;
  onDelete: () => void;
  onShare: () => void;
  onExport: () => void;
  onImport: (file: File) => void;
  onPlay: () => void;
  onClose: () => void;
}

const THEME_CARDS: {
  id: 'rooftops' | 'plaza' | 'highway';
  name: string;
  glyph: string;
  grad: string;
  Icon: React.FC<{ className?: string }>;
}[] = [
  { id: 'rooftops', name: 'ROOFTOPS', glyph: '▦◢◎', grad: 'from-sky-600/80 to-blue-950/80', Icon: Building2 },
  { id: 'plaza', name: 'PLAZA', glyph: '▟━▬', grad: 'from-emerald-600/80 to-teal-950/80', Icon: Landmark },
  { id: 'highway', name: 'HIGHWAY', glyph: '➤◎◎', grad: 'from-amber-600/80 to-rose-950/80', Icon: Route },
];

const iconBtn =
  'pointer-events-auto w-11 h-11 rounded-full bg-black/60 backdrop-blur border border-white/20 ' +
  'text-white flex items-center justify-center active:scale-90 transition shadow-lg';

export const BuilderPanel: React.FC<Props> = (p) => {
  const fileRef = useRef<HTMLInputElement>(null);
  const selected = p.layout.pieces.find((pc) => pc.id === p.selectedId) ?? null;

  return (
    <div className="fixed inset-0 z-40 pointer-events-none select-none text-white">
      {/* Top row: theme generator cards + spot name/count + PLAY.
          Portrait-fit (2026-12-14 fix): cards flex-shrink instead of fixed
          width, PLAY/close never clip, name/count moves to a chip under
          the bar on narrow screens. Card text stacks (glyph / name /
          BUILD on separate lines) so name and BUILD can never collide. */}
      <div className="absolute top-0 left-0 right-0 pt-[max(0.6rem,env(safe-area-inset-top))] px-3">
        <div className="flex items-start gap-2">
          <div className="flex gap-2 flex-1 min-w-0 min-[640px]:flex-none">
            {THEME_CARDS.map((t) => (
              <button key={t.id} onClick={() => p.onGenerate(t.id)}
                aria-label={`Build ${t.name.toLowerCase()} spot`}
                className={`pointer-events-auto relative flex-1 min-w-0 max-w-[6.5rem] min-[640px]:flex-none min-[640px]:w-[5.4rem] h-16 rounded-2xl overflow-hidden text-left
                  bg-gradient-to-br ${t.grad} border-2 active:scale-[0.96] transition shadow-xl
                  ${p.layout.theme === t.id ? 'border-amber-300 shadow-[0_0_18px_rgba(245,158,11,0.5)]' : 'border-white/15'}`}>
                <div className="flex flex-col justify-between h-full px-1.5 min-[480px]:px-2 py-1.5">
                  <div className="flex items-start justify-between gap-1">
                    <span className="text-sm leading-none tracking-widest text-white/90 truncate">{t.glyph}</span>
                    <t.Icon className="w-4 h-4 shrink-0 text-white/70" />
                  </div>
                  <div className="min-w-0">
                    <div className="font-black italic text-[9px] min-[480px]:text-[13px] leading-none tracking-tighter min-[480px]:tracking-tight truncate
                      drop-shadow-[0_2px_3px_rgba(0,0,0,0.9)]">{t.name}</div>
                    <div className="text-[8px] font-black tracking-widest text-amber-300 leading-none mt-1">BUILD</div>
                  </div>
                </div>
              </button>
            ))}
          </div>

          <div className="hidden min-[640px]:block flex-1 min-w-0 pt-1 text-center">
            <div className="font-black italic text-lg leading-none truncate drop-shadow-[0_2px_4px_rgba(0,0,0,0.9)]">
              {p.layout.name}
            </div>
            <div className="text-[11px] font-black tracking-widest text-amber-300 mt-1">
              {p.layout.pieces.length} PIECES
            </div>
          </div>

          <button onClick={p.onPlay} aria-label="Play this spot"
            className="pointer-events-auto shrink-0 h-16 px-3 min-[480px]:px-5 rounded-2xl bg-rose-600 hover:bg-rose-500
              font-black italic text-base min-[480px]:text-xl tracking-wide flex items-center gap-1.5
              shadow-[0_10px_30px_rgba(225,29,72,0.55)] active:scale-[0.96] transition border-2 border-rose-300/60">
            <Play className="w-6 h-6 fill-current" /> PLAY
          </button>
          <button onClick={p.onClose} aria-label="Close builder" className={`${iconBtn} mt-1 shrink-0`}>
            <X className="w-5 h-5" />
          </button>
        </div>

        {/* Narrow screens: spot name/count chip under the top bar */}
        <div className="min-[640px]:hidden mt-2 flex justify-center">
          <div className="px-3 py-1 rounded-full bg-black/55 backdrop-blur border border-white/15
            font-black italic text-sm leading-none whitespace-nowrap">
            {p.layout.name}
            <span className="text-amber-300 text-[11px] tracking-widest not-italic ml-2">
              {p.layout.pieces.length} PIECES
            </span>
          </div>
        </div>
      </div>

      {/* Right rail: share / export / import / clear */}
      <div className="absolute right-3 top-1/2 -translate-y-1/2 flex flex-col gap-2.5">
        <button onClick={p.onShare} aria-label="Share spot link" className={iconBtn}>
          <Share2 className="w-5 h-5" />
        </button>
        <button onClick={p.onExport} aria-label="Export spot file" className={iconBtn}>
          <Download className="w-5 h-5" />
        </button>
        <button onClick={() => fileRef.current?.click()} aria-label="Import spot file" className={iconBtn}>
          <Upload className="w-5 h-5" />
        </button>
        <button onClick={p.onClear} aria-label="Clear all pieces"
          className={`${iconBtn} !border-rose-400/50 text-rose-300`}>
          <Eraser className="w-5 h-5" />
        </button>
        <input ref={fileRef} type="file" accept=".json,application/json" className="hidden"
          onChange={(e) => {
            const f = e.target.files?.[0];
            if (f) p.onImport(f);
            e.target.value = '';
          }} />
      </div>

      {/* Placing hint chip — glyph + name only */}
      {p.placing && (
        <div className="absolute left-1/2 -translate-x-1/2 bottom-32 px-4 py-2 rounded-full
          bg-cyan-500/90 font-black italic text-sm shadow-[0_6px_24px_rgba(6,182,212,0.6)]
          flex items-center gap-2">
          <span className="text-lg leading-none">{PIECE_DEFS[p.placing].glyph}</span>
          TAP TO DROP · {PIECE_DEFS[p.placing].label}
        </div>
      )}

      {/* Selected-piece floating icon bar */}
      {selected && !p.placing && (
        <div className="absolute left-1/2 -translate-x-1/2 bottom-32 flex items-center gap-2
          px-3 py-2 rounded-full bg-black/65 backdrop-blur border border-amber-300/50 shadow-2xl">
          <div className="flex items-center gap-1.5 pr-1">
            <span className="text-xl leading-none text-amber-300">{PIECE_DEFS[selected.type].glyph}</span>
            <span className="font-black italic text-xs tracking-wide">{PIECE_DEFS[selected.type].label}</span>
          </div>
          <button onClick={p.onRotate} aria-label="Rotate" className={iconBtn}>
            <RotateCw className="w-5 h-5" />
          </button>
          <button onClick={() => p.onRaise(1)} aria-label="Raise" className={iconBtn}>
            <ChevronsUp className="w-5 h-5" />
          </button>
          <button onClick={() => p.onRaise(-1)} aria-label="Lower" className={iconBtn}>
            <ChevronsDown className="w-5 h-5" />
          </button>
          <button onClick={() => p.onScale(1)} aria-label="Bigger" className={iconBtn}>
            <Plus className="w-5 h-5" />
          </button>
          <button onClick={() => p.onScale(-1)} aria-label="Smaller" className={iconBtn}>
            <Minus className="w-5 h-5" />
          </button>
          <button onClick={p.onDuplicate} aria-label="Duplicate" className={iconBtn}>
            <Copy className="w-5 h-5" />
          </button>
          <button onClick={p.onDelete} aria-label="Delete"
            className={`${iconBtn} !border-rose-400/60 text-rose-300`}>
            <Trash2 className="w-5 h-5" />
          </button>
        </div>
      )}

      {/* Bottom tray: piece picture cards */}
      <div className="absolute bottom-0 left-0 right-0 pb-[max(0.6rem,env(safe-area-inset-bottom))]">
        <div className="flex gap-2 overflow-x-auto px-3 pb-1 pt-2
          bg-gradient-to-t from-black/75 via-black/45 to-transparent">
          {PIECE_TYPES.map((t) => {
            const def = PIECE_DEFS[t];
            const active = p.placing === t;
            const count = p.layout.pieces.filter((pc) => pc.type === t).length;
            return (
              <button key={t} onClick={() => p.onPickPiece(active ? null : t)}
                aria-label={`Place ${def.label.toLowerCase()}`}
                className={`pointer-events-auto relative shrink-0 w-[4.4rem] h-[5.2rem] rounded-2xl
                  flex flex-col items-center justify-center gap-1 border-2 active:scale-[0.94] transition
                  ${active
                    ? 'bg-cyan-500/85 border-cyan-200 shadow-[0_0_20px_rgba(6,182,212,0.65)] -translate-y-1.5'
                    : 'bg-zinc-900/80 backdrop-blur border-white/15'}`}>
                {count > 0 && (
                  <div className="absolute top-1 right-1 min-w-5 h-5 px-1 rounded-full bg-amber-400
                    text-black text-[11px] font-black flex items-center justify-center">{count}</div>
                )}
                <div className={`text-3xl leading-none ${active ? 'text-white' : 'text-amber-300'}`}>
                  {def.glyph}
                </div>
                <div className="font-black italic text-[11px] tracking-wide leading-none">{def.label}</div>
              </button>
            );
          })}
        </div>
      </div>
    </div>
  );
};
