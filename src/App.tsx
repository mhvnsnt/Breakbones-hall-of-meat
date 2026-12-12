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
    setVehicle(m === 'skateboard' ? 'skateboard' : m === 'foot' ? 'foot' : m === 'bikes' ? 'bmx' : 'cart');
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
  });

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
      if (customMarker) {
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

      {/* 3. 3D WebGL Three.js Canvas Scene */}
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
      />

      {/* 4. Responsive Mobile & Desktop HUD Overlay */}
      <GameHUD
        vehicle={vehicle}
        isAirborne={stats.airTime > 0.15}
        score={stats.score}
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
        multiplier={stats.multiplier}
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
      />

      {/* 5. Modals */}
      {showXRay && ragdollRef.current && (
        <XRayDamageViewer
          bones={ragdollRef.current.bones}
          totalBill={stats.hospitalBill}
          score={stats.score}
          multiplier={stats.multiplier}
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
          onMainMenu={() => { setShowPause(false); setShowStart(true); }}
          isMuted={isMuted}
          onToggleSound={toggleSound}
          isMusicOn={isMusicOn}
          onToggleMusic={toggleMusic}
        />
      )}

      {showStart && (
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
          onDropIn={() => { setShowStart(false); handleRespawn(); }}
          onHowToPlay={() => setShowControlsHelp(true)}
        />
      )}
    </div>
  );
}
