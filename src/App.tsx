/**
 * @license
 * SPDX-License-Identifier: Apache-2.0
 */

import React, { useState, useRef, useEffect } from 'react';
import * as THREE from 'three';
import { GameCanvas } from './components/GameCanvas';
import { GameHUD } from './components/GameHUD';
import { MainMenu } from './components/MainMenu';
import { HowToPlay } from './components/HowToPlay';
import { PauseMenu } from './components/PauseMenu';
import { XRayDamageViewer } from './components/XRayDamageViewer';
import { LocationSelector } from './components/LocationSelector';
import { ChallengesModal } from './components/ChallengesModal';
import { RagdollPhysics } from './physics/ragdoll';
import { STUNT_SPOTS } from './game/stuntWorld';
import { VehicleType, RagdollPose, StuntSpot, Challenge, GameMode, GrabType } from './types/game';
import { soundEngine } from './audio/soundEngine';
import { BuilderPanel } from './components/BuilderPanel';
import { MeatCard } from './components/MeatCard';
import { ErrorBoundary } from './components/ErrorBoundary';
import {
  SpotLayout, PieceType, generateSpot, emptyLayout, newPiece,
  saveLayout, loadLayout, exportJSON, importJSON, packLayout, unpackLayout, layoutSpawn,
} from './game/spotData';
import { MeatSnapshot } from './game/meatScoring';
import confetti from 'canvas-confetti';

const INITIAL_CHALLENGES: Challenge[] = [
  {
    id: 'c1',
    title: 'Six-Figure Patient',
    description: 'Rack up at least $100,000 in a single emergency medical bill.',
    targetBill: 100000,
    targetBones: 0,
    targetAirtime: 0,
    completed: false,
    rewardPoints: 25000,
  },
  {
    id: 'c2',
    title: 'Compound Carnage',
    description: 'Break 4 or more distinct bones in a single wipeout.',
    targetBill: 0,
    targetBones: 4,
    targetAirtime: 0,
    completed: false,
    rewardPoints: 30000,
  },
  {
    id: 'c3',
    title: 'Skyline Diver',
    description: 'Achieve at least 50 meters of horizontal flight distance.',
    targetBill: 0,
    targetBones: 0,
    targetAirtime: 4,
    completed: false,
    rewardPoints: 18000,
  },
  {
    id: 'c4',
    title: 'Spinal Tumble',
    description: 'Execute at least 3 full rotations while bailing.',
    targetBill: 0,
    targetBones: 0,
    targetAirtime: 0,
    completed: false,
    rewardPoints: 20000,
  },
];

export default function App() {
  const [vehicle, setVehicle] = useState<VehicleType>('skateboard');

  // Start-screen / mode / character state
  const [showStart, setShowStart] = useState<boolean>(true);
  const [gameMode, setGameMode] = useState<GameMode>('skateboard');
  const [characterId, setCharacterId] = useState<string>('laura');
  const [grab, setGrab] = useState<GrabType>('none');
  const [tint, setTint] = useState<string | null>(null);
  const [muscleTension, setMuscleTension] = useState<number>(0.85);
  const [flipSignal, setFlipSignal] = useState<{ kind: string; n: number }>({ kind: '', n: 0 });
  const [tauntSignal, setTauntSignal] = useState<{ n: number }>({ n: 0 });
  const [ledgeSignal, setLedgeSignal] = useState<{ n: number }>({ n: 0 });

  const fireFlip = (kind: string) => setFlipSignal(prev => ({ kind, n: prev.n + 1 }));
  const fireTaunt = () => setTauntSignal(prev => ({ n: prev.n + 1 }));
  const fireLedge = () => setLedgeSignal(prev => ({ n: prev.n + 1 }));

  const selectMode = (m: GameMode) => {
    setGameMode(m);
    setVehicle(m === 'skateboard' ? 'skateboard' : m === 'foot' ? 'foot'
      : m === 'bikes' ? 'bmx' : m === 'pogo' ? 'pogo' : m === 'unicycle' ? 'unicycle' : 'cart');
  };
  // Wave 2: live HUD snapshot + in-game vehicle switch (keys/HUD pills)
  const [wave2Hud, setWave2Hud] = useState<any>(null);
  const selectVehicle = (v: VehicleType) => {
    setVehicle(v);
    setGameMode(v === 'skateboard' ? 'skateboard' : v === 'foot' ? 'foot'
      : v === 'bmx' ? 'bikes' : v === 'pogo' ? 'pogo' : v === 'unicycle' ? 'unicycle' : 'vehicle');
  };

  // Muscle tension keys: - / =
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (e.code === 'Minus') setMuscleTension(t => Math.max(0, +(t - 0.1).toFixed(2)));
      if (e.code === 'Equal') setMuscleTension(t => Math.min(1, +(t + 0.1).toFixed(2)));
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, []);
  const [currentPose, setCurrentPose] = useState<RagdollPose>('none');
  const [isBailed, setIsBailed] = useState<boolean>(false);
  const [isSlowMo, setIsSlowMo] = useState<boolean>(false);
  const [activeSpot, setActiveSpot] = useState<StuntSpot>(STUNT_SPOTS[0]);
  const [customMarker, setCustomMarker] = useState<[number, number, number] | null>(null);

  // Modals & Panels
  const [showXRay, setShowXRay] = useState<boolean>(false);
  const [showLocations, setShowLocations] = useState<boolean>(false);
  const [showChallenges, setShowChallenges] = useState<boolean>(false);
  const [showControlsHelp, setShowControlsHelp] = useState<boolean>(false);
  const [showPause, setShowPause] = useState<boolean>(false);

  // Audio State
  const [isMuted, setIsMuted] = useState<boolean>(false);
  const [isMusicOn, setIsMusicOn] = useState<boolean>(false);

  // Telemetry & Floating Popups
  const [stats, setStats] = useState({
    speed: 0,
    airTime: 0,
    flightDist: 0,
    hospitalBill: 0,
    brokenCount: 0,
    score: 0,
    multiplier: 1.0,
    rotations: 0,
    isContact: false,
  });

  // Self-building layer: layout is data — saved on device, shareable by
  // link (?spot=), generated by theme, edited live in BUILD mode.
  const [layout, setLayout] = useState<SpotLayout>(() => {
    try {
      const fromLink = unpackLayout(new URLSearchParams(window.location.search).get('spot') ?? '');
      if (fromLink) return fromLink;
    } catch { /* fall through */ }
    try { return loadLayout() ?? generateSpot('rooftops'); }
    catch { return emptyLayout(); }
  });
  const [buildMode, setBuildMode] = useState<boolean>(false);
  const [placing, setPlacing] = useState<PieceType | null>(null);
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [spawnFromLayout, setSpawnFromLayout] = useState<boolean>(false);
  const [meatSnap, setMeatSnap] = useState<MeatSnapshot | null>(null);
  const [gestureSignal, setGestureSignal] = useState<{ name: string; n: number }>({ name: '', n: 0 });
  const [pushOffSignal, setPushOffSignal] = useState<{ n: number }>({ n: 0 });
  const [shareFlash, setShareFlash] = useState<string>('');

  useEffect(() => { saveLayout(layout); }, [layout]);

  const editPiece = (id: string, fn: (pc: SpotLayout['pieces'][number]) => SpotLayout['pieces'][number]) =>
    setLayout(l => ({ ...l, pieces: l.pieces.map(pc => (pc.id === id ? fn(pc) : pc)) }));

  const [floatingDamage, setFloatingDamage] = useState<{ id: number; text: string; bill: number }[]>([]);
  const [challenges, setChallenges] = useState<Challenge[]>(INITIAL_CHALLENGES);

  // Input states from Mobile HUD or touch
  const [virtualInput, setVirtualInput] = useState({
    x: 0,
    y: 0,
    jump: false,
    sprint: false,
  });

  const ragdollRef = useRef<RagdollPhysics | null>(null);

  // Check Challenge completions on stats update
  useEffect(() => {
    setChallenges(prev =>
      prev.map(c => {
        if (c.completed) return c;
        let isMet = false;
        if (c.id === 'c1' && stats.hospitalBill >= c.targetBill) isMet = true;
        if (c.id === 'c2' && stats.brokenCount >= c.targetBones) isMet = true;
        if (c.id === 'c3' && stats.flightDist >= 50) isMet = true;
        if (c.id === 'c4' && stats.rotations >= 3) isMet = true;

        if (isMet) {
          confetti({ particleCount: 50, spread: 60, origin: { y: 0.8 } });
          return { ...c, completed: true };
        }
        return c;
      })
    );
  }, [stats]);

  const handleBail = () => {
    if (!isBailed && ragdollRef.current) {
      ragdollRef.current.triggerBail();
      setIsBailed(true);
    }
  };

  const handleRespawn = () => {
    if (ragdollRef.current) {
      const ls = spawnFromLayout ? layoutSpawn(layout) : null;
      if (ls) {
        ragdollRef.current.resetTo(new THREE.Vector3(...ls.pos), ls.rotY);
      } else if (customMarker) {
        ragdollRef.current.resetTo(new THREE.Vector3(...customMarker), activeSpot.spawnRotation);
      } else {
        ragdollRef.current.resetTo(new THREE.Vector3(...activeSpot.spawnPosition), activeSpot.spawnRotation);
      }
      setIsBailed(false);
      setShowXRay(false);
    }
  };

  const handleBoneImpact = (boneName: string, bill: number) => {
    const id = Date.now() + Math.random();
    setFloatingDamage(prev => [...prev.slice(-3), { id, text: boneName, bill }]);
    setTimeout(() => {
      setFloatingDamage(prev => prev.filter(f => f.id !== id));
    }, 2400);
  };

  const toggleSound = () => {
    const muted = soundEngine.toggleMute();
    setIsMuted(muted);
  };

  const toggleMusic = () => {
    const playing = soundEngine.toggleMusic();
    setIsMusicOn(playing);
  };

  const setCustomDropMarker = () => {
    if (ragdollRef.current) {
      const pos = ragdollRef.current.characterPos;
      setCustomMarker([pos.x, pos.y, pos.z]);
    }
  };

  const returnToCustomMarker = () => {
    if (customMarker && ragdollRef.current) {
      ragdollRef.current.resetTo(new THREE.Vector3(...customMarker), activeSpot.spawnRotation);
      setIsBailed(false);
    }
  };

  const enterBuild = () => { setShowStart(false); setShowPause(false); setBuildMode(true); };
  const playBuiltSpot = () => {
    setBuildMode(false); setPlacing(null); setSelectedId(null);
    setSpawnFromLayout(true);
    setTimeout(() => {
      const ls = layoutSpawn(layout);
      if (ls && ragdollRef.current) {
        ragdollRef.current.resetTo(new THREE.Vector3(...ls.pos), ls.rotY);
        setIsBailed(false); setShowXRay(false);
      } else handleRespawn();
    }, 60);
  };
  const shareSpot = async () => {
    const url = `${window.location.origin}${window.location.pathname}?spot=${packLayout(layout)}`;
    try { await navigator.clipboard.writeText(url); setShareFlash('LINK COPIED — SEND IT'); }
    catch { setShareFlash(url); }
    setTimeout(() => setShareFlash(''), 3200);
  };
  const exportSpot = () => {
    const blob = new Blob([exportJSON(layout)], { type: 'application/json' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `${layout.name.replace(/\s+/g, '-').toLowerCase() || 'breakbones-spot'}.json`;
    a.click();
    URL.revokeObjectURL(a.href);
  };
  const importSpot = async (file: File) => {
    const l = importJSON(await file.text());
    if (l) { setLayout(l); setSelectedId(null); setShareFlash('SPOT LOADED'); }
    else setShareFlash('THAT FILE IS NOT A SPOT');
    setTimeout(() => setShareFlash(''), 3200);
  };

  return (
    <div className="relative w-screen h-screen overflow-hidden bg-black select-none font-sans text-white">

      {/* 2. Floating Damage Popups (Skate 3 Style Bone Crack Notifications) */}
      <div className="absolute top-20 left-1/2 -translate-x-1/2 z-30 pointer-events-none flex flex-col items-center gap-1.5">
        {floatingDamage.map(item => (
          <div
            key={item.id}
            className="bg-black/85 border-2 border-rose-500 px-4 py-2 rounded-xl text-center shadow-[0_0_20px_rgba(225,29,72,0.6)] animate-in zoom-in-90 slide-in-from-top-4 duration-150"
          >
            <div className="text-xs font-black tracking-widest text-rose-400 uppercase font-mono">
              💥 {item.text}
            </div>
            <div className="text-sm font-black text-emerald-400 font-mono tabular-nums">
              +${item.bill.toLocaleString()} HOSPITAL BILL
            </div>
          </div>
        ))}
      </div>

      {/* 3. 3D WebGL Three.js Canvas Scene — boundary so a canvas crash
          can never blank the menu (2026-12-14 blank-page fix) */}
      <ErrorBoundary label="3D VIEW">
      <GameCanvas
        vehicle={vehicle}
        currentPose={currentPose}
        isBailed={isBailed}
        isSlowMo={isSlowMo}
        onBailChange={setIsBailed}
        onPoseChange={setCurrentPose}
        onStatsUpdate={setStats}
        onBoneImpact={handleBoneImpact}
        onCrashSettled={() => setShowXRay(true)}
        characterId={characterId}
        grab={grab}
        tint={tint}
        muscleTension={muscleTension}
        flipSignal={flipSignal}
        tauntSignal={tauntSignal}
        ledgeSignal={ledgeSignal}
        ragdollRef={ragdollRef}
        activeSpot={activeSpot}
        virtualInput={virtualInput}
        layout={layout}
        buildMode={buildMode}
        placing={placing}
        selectedId={selectedId}
        onPlacePiece={(x, y, z) => {
          if (!placing) return;
          const pc = newPiece(placing, x, y, z);
          setLayout(l => ({ ...l, pieces: [...l.pieces, pc] }));
          setSelectedId(pc.id);
        }}
        onSelectPiece={setSelectedId}
        onMovePiece={(id, x, y, z) => editPiece(id, pc => ({ ...pc, x, y, z }))}
        onMeat={setMeatSnap}
        gestureSignal={gestureSignal}
        pushOffSignal={pushOffSignal}
        onWave2Hud={setWave2Hud}
        onVehicleChange={selectVehicle}
      />
      </ErrorBoundary>

      {/* Live Hall of Meat card: bill headline, 4 buckets, combo, X-ray */}
      {!buildMode && meatSnap && ragdollRef.current && (
        <ErrorBoundary label="MEAT CARD" compact>
          <MeatCard snap={meatSnap} bones={ragdollRef.current.bones} />
        </ErrorBoundary>
      )}
      {shareFlash && (
        <div className="absolute top-[16%] left-1/2 -translate-x-1/2 z-50 pointer-events-none">
          <span className="text-2xl font-black italic text-white bg-rose-600/90 px-5 py-2 rounded-2xl shadow-2xl">{shareFlash}</span>
        </div>
      )}

      {/* Builder tray (Spawn-style self-building) */}
      {buildMode && (
        <ErrorBoundary label="BUILDER" compact>
        <BuilderPanel
          layout={layout}
          placing={placing}
          selectedId={selectedId}
          onPickPiece={setPlacing}
          onGenerate={theme => { setLayout(generateSpot(theme)); setSelectedId(null); setPlacing(null); }}
          onClear={() => { setLayout(emptyLayout()); setSelectedId(null); }}
          onRotate={() => selectedId && editPiece(selectedId, pc => ({ ...pc, rotY: pc.rotY + Math.PI / 4 }))}
          onRaise={dir => selectedId && editPiece(selectedId, pc => ({ ...pc, y: Math.max(0, pc.y + dir * 0.5) }))}
          onScale={dir => selectedId && editPiece(selectedId, pc => ({ ...pc, scale: Math.min(3, Math.max(0.4, pc.scale * (dir > 0 ? 1.15 : 0.87))) }))}
          onDuplicate={() => {
            const src = layout.pieces.find(pc => pc.id === selectedId);
            if (!src) return;
            const copy = { ...src, id: `${src.id}-copy-${Date.now()}`, x: src.x + 3, z: src.z + 3 };
            setLayout(l => ({ ...l, pieces: [...l.pieces, copy] }));
            setSelectedId(copy.id);
          }}
          onDelete={() => {
            if (!selectedId) return;
            setLayout(l => ({ ...l, pieces: l.pieces.filter(pc => pc.id !== selectedId) }));
            setSelectedId(null);
          }}
          onShare={shareSpot}
          onExport={exportSpot}
          onImport={importSpot}
          onPlay={playBuiltSpot}
          onClose={() => { setBuildMode(false); setPlacing(null); }}
        />
        </ErrorBoundary>
      )}

      {/* 4. Responsive Mobile & Desktop HUD Overlay */}
      {!buildMode && <GameHUD
        vehicle={vehicle}
        isAirborne={stats.airTime > 0.15}
        score={meatSnap && (meatSnap.active || meatSnap.closed) ? meatSnap.total : stats.score}
        onPause={() => setShowPause(true)}
        isBailed={isBailed}
        onBail={handleBail}
        currentPose={currentPose}
        onSetPose={setCurrentPose}
        onJump={() => {
          setVirtualInput(prev => ({ ...prev, jump: true }));
          setTimeout(() => setVirtualInput(prev => ({ ...prev, jump: false })), 150);
        }}
        onSprintToggle={sprint => setVirtualInput(prev => ({ ...prev, sprint }))}
        onRespawn={handleRespawn}
        onOpenXRay={() => setShowXRay(true)}
        brokenBonesCount={stats.brokenCount}
        hospitalBill={stats.hospitalBill}
        speed={stats.speed}
        multiplier={meatSnap && (meatSnap.active || meatSnap.closed) ? meatSnap.multiplier : stats.multiplier}
        isSlowMo={isSlowMo}
        onToggleSlowMo={() => setIsSlowMo(!isSlowMo)}
        onMoveInput={(x, y) => setVirtualInput(prev => ({ ...prev, x, y }))}
        grab={grab}
        onSetGrab={setGrab}
        muscleTension={muscleTension}
        onSetMuscleTension={setMuscleTension}
        onFlip={fireFlip}
        onTaunt={fireTaunt}
        onLedgeGrab={fireLedge}
        gameMode={gameMode}
        onSlowMoHold={setIsSlowMo}
        isContact={stats.isContact}
        onPushOff={() => setPushOffSignal(prev => ({ n: prev.n + 1 }))}
        onGesture={name => setGestureSignal(prev => ({ name, n: prev.n + 1 }))}
        onBuild={enterBuild}
        wave2Hud={wave2Hud}
        onSelectVehicle={selectVehicle}
      />}

      {/* 5. Modals */}
      {showXRay && ragdollRef.current && (
        <XRayDamageViewer
          bones={ragdollRef.current.bones}
          totalBill={stats.hospitalBill}
          score={meatSnap && meatSnap.closed ? meatSnap.total : stats.score}
          multiplier={meatSnap && meatSnap.closed ? meatSnap.multiplier : stats.multiplier}
          rotations={stats.rotations}
          flightDistance={stats.flightDist}
          onClose={() => setShowXRay(false)}
          onRespawn={handleRespawn}
          onCelebrate={() => {
            confetti({ particleCount: 160, spread: 100, origin: { y: 0.6 } });
            fireTaunt();
          }}
        />
      )}

      {showLocations && (
        <LocationSelector
          currentSpotId={activeSpot.id}
          onSelectSpot={spot => {
            setActiveSpot(spot);
            setIsBailed(false);
          }}
          onSetCustomMarker={setCustomDropMarker}
          onReturnCustomMarker={returnToCustomMarker}
          hasCustomMarker={customMarker !== null}
          onClose={() => setShowLocations(false)}
        />
      )}

      {showChallenges && (
        <ChallengesModal
          challenges={challenges}
          totalScore={stats.score}
          onClose={() => setShowChallenges(false)}
        />
      )}

      {showControlsHelp && (
        <HowToPlay onClose={() => setShowControlsHelp(false)} initialMode={gameMode} />
      )}

      {showPause && !showStart && (
        <PauseMenu
          onResume={() => setShowPause(false)}
          onRespawn={() => { setShowPause(false); handleRespawn(); }}
          onSpots={() => { setShowPause(false); setShowLocations(true); }}
          onBounties={() => { setShowPause(false); setShowChallenges(true); }}
          onXRay={() => { setShowPause(false); setShowXRay(true); }}
          onHowToPlay={() => { setShowPause(false); setShowControlsHelp(true); }}
          onBuild={enterBuild}
          onMainMenu={() => { setShowPause(false); setShowStart(true); }}
          isMuted={isMuted}
          onToggleSound={toggleSound}
          isMusicOn={isMusicOn}
          onToggleMusic={toggleMusic}
        />
      )}

      {showStart && (
        <ErrorBoundary label="MENU">
        <MainMenu
          gameMode={gameMode}
          onSelectMode={selectMode}
          characterId={characterId}
          onSelectCharacter={setCharacterId}
          tint={tint}
          onSelectTint={setTint}
          spots={STUNT_SPOTS}
          activeSpotId={activeSpot.id}
          onSelectSpot={(spot) => { setActiveSpot(spot); setIsBailed(false); }}
          onDropIn={() => { setShowStart(false); setSpawnFromLayout(false); setTimeout(handleRespawn, 60); }}
          onBuild={enterBuild}
          onHowToPlay={() => setShowControlsHelp(true)}
        />
        </ErrorBoundary>
      )}
    </div>
  );
}
