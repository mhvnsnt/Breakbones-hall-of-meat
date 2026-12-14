import React from 'react';

/**
 * ERROR BOUNDARY — blank-page insurance (2026-12-14).
 * After the self-building + skate systems landed, the live page rendered
 * blank white: a runtime throw anywhere in the tree (most likely the 3D
 * canvas effect, which mounts behind the menu) unmounted the whole app
 * because nothing caught it. Every major surface now sits inside one of
 * these: if the canvas dies, the menu still shows; if a panel dies, the
 * game still runs. The fallback is a game-styled card, never a white page.
 */

interface Props {
  /** Short name shown on the fallback card, e.g. "3D VIEW". */
  label: string;
  children: React.ReactNode;
  /** Compact fallback (small pill) instead of the full card. */
  compact?: boolean;
}

interface State {
  error: Error | null;
}

export class ErrorBoundary extends React.Component<Props, State> {
  state: State = { error: null };

  static getDerivedStateFromError(error: Error): State {
    return { error };
  }

  componentDidCatch(error: Error, info: React.ErrorInfo) {
    // Keep the real error visible in the console for diagnosis.
    console.error(`[Breakbones] ${this.props.label} crashed:`, error, info.componentStack);
  }

  render() {
    if (!this.state.error) return this.props.children;

    if (this.props.compact) {
      return (
        <div className="absolute top-3 left-1/2 -translate-x-1/2 z-50 px-4 py-2 rounded-full bg-rose-600/90 text-white text-xs font-black tracking-widest">
          {this.props.label} HIT A SNAG — GAME STILL RUNNING
        </div>
      );
    }

    return (
      <div className="absolute inset-0 z-30 flex items-center justify-center bg-zinc-950 text-white select-none">
        <div className="max-w-sm mx-4 text-center">
          <div className="text-[11px] font-black tracking-[0.5em] text-amber-400">HALL OF MEAT</div>
          <div className="mt-2 text-4xl font-black italic leading-none">
            {this.props.label} <span className="text-rose-500">WIPED OUT</span>
          </div>
          <p className="mt-3 text-sm font-bold text-zinc-300">
            That part crashed, but the game is still here. Reload and drop back in.
          </p>
          <button
            onClick={() => window.location.reload()}
            className="mt-5 w-full py-3.5 rounded-2xl bg-rose-600 hover:bg-rose-500 font-black italic text-xl tracking-wide active:scale-[0.98] transition"
          >
            RELOAD
          </button>
          <p className="mt-3 text-[11px] font-mono text-zinc-500 break-words">
            {String(this.state.error?.message ?? this.state.error)}
          </p>
        </div>
      </div>
    );
  }
}
