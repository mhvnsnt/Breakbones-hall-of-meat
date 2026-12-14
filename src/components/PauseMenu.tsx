import React from 'react';
import { Play, RotateCcw, MapPin, Trophy, Activity, Gamepad2, Home, Volume2, VolumeX, Music, Hammer } from 'lucide-react';

/** PAUSE — clean icon rows, no text dump (boss order 2026-12-12). */
interface Props {
  onResume: () => void;
  onRespawn: () => void;
  onSpots: () => void;
  onBounties: () => void;
  onXRay: () => void;
  onHowToPlay: () => void;
  onMainMenu: () => void;
  /** BUILD mode — optional until App wires it; row hides when absent. */
  onBuild?: () => void;
  isMuted: boolean;
  onToggleSound: () => void;
  isMusicOn: boolean;
  onToggleMusic: () => void;
}

export const PauseMenu: React.FC<Props> = (p) => {
  const row = (icon: React.ReactNode, label: string, fn: () => void, hot = false) => (
    <button onClick={fn}
      className={`w-full flex items-center gap-3 px-4 py-3.5 rounded-2xl font-black italic text-lg active:scale-[0.98] transition
        ${hot ? 'bg-rose-600 text-white shadow-[0_8px_24px_rgba(225,29,72,0.45)]' : 'bg-white/10 text-white hover:bg-white/15'}`}>
      {icon}<span>{label}</span>
    </button>
  );
  return (
    <div className="fixed inset-0 z-50 bg-black/70 backdrop-blur-md flex items-center justify-center p-4 select-none">
      <div className="w-full max-w-xs">
        <h2 className="text-center text-4xl font-black italic text-white -rotate-1 drop-shadow-[0_3px_0_rgba(225,29,72,0.85)]">PAUSED</h2>
        <div className="mt-5 space-y-2">
          {row(<Play className="w-6 h-6 fill-current" />, 'KEEP GOING', p.onResume, true)}
          {row(<RotateCcw className="w-6 h-6" />, 'RESET', p.onRespawn)}
          {row(<MapPin className="w-6 h-6 text-amber-400" />, 'SPOTS', p.onSpots)}
          {row(<Trophy className="w-6 h-6 text-rose-400" />, 'BOUNTIES', p.onBounties)}
          {row(<Activity className="w-6 h-6 text-emerald-400" />, 'X-RAY', p.onXRay)}
          {p.onBuild && row(<Hammer className="w-6 h-6 text-amber-400" />, 'BUILD', p.onBuild)}
          {row(<Gamepad2 className="w-6 h-6 text-sky-400" />, 'HOW TO PLAY', p.onHowToPlay)}
          {row(<Home className="w-6 h-6" />, 'MAIN MENU', p.onMainMenu)}
        </div>
        <div className="flex justify-center gap-3 mt-4">
          <button onClick={p.onToggleSound} aria-label="Sound"
            className="w-11 h-11 rounded-full bg-white/10 text-white flex items-center justify-center active:scale-90">
            {p.isMuted ? <VolumeX className="w-5 h-5 text-rose-400" /> : <Volume2 className="w-5 h-5" />}
          </button>
          <button onClick={p.onToggleMusic} aria-label="Music"
            className={`w-11 h-11 rounded-full flex items-center justify-center active:scale-90 ${p.isMusicOn ? 'bg-amber-500 text-black' : 'bg-white/10 text-white'}`}>
            <Music className="w-5 h-5" />
          </button>
        </div>
      </div>
    </div>
  );
};
