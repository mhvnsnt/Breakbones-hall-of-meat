import React, { useEffect, useRef, useState } from 'react';
import * as THREE from 'three';
import { RagdollPhysics } from '../physics/ragdoll';
import { StuntWorld, STUNT_SPOTS } from '../game/stuntWorld';
import { DestructiblesManager } from '../physics/destructibles';
import { VehicleType, RagdollPose, StuntSpot, Challenge, GrabType } from '../types/game';
import { CharacterModel, CHARACTERS } from '../character/characterModel';
import { soundEngine } from '../audio/soundEngine';
import { BuilderWorld } from '../game/builderWorld';
import { SpotLayout, PieceType, PIECE_SIZE } from '../game/spotData';
import { MeatScoring, MeatSnapshot } from '../game/meatScoring';
import { createWave2Session, stepWave2Session } from '../chimera-wave2/breakbones-wave2.mjs';
import { createTheater, theaterRecord, theaterPlay, theaterPause, theaterStep,
  theaterScrub, theaterDuration, createNearMiss, stepNearMiss, aabbClearance }
  from '../chimera-wave3/breakbones-wave3.mjs';

interface GameCanvasProps {
  vehicle: VehicleType;
  currentPose: RagdollPose;
  isBailed: boolean;
  isSlowMo: boolean;
  onBailChange: (bailed: boolean) => void;
  onPoseChange: (pose: RagdollPose) => void;
  onStatsUpdate: (stats: {
    speed: number;
    airTime: number;
    flightDist: number;
    hospitalBill: number;
    brokenCount: number;
    score: number;
    multiplier: number;
    rotations: number;
    isContact: boolean;
  }) => void;
  onBoneImpact: (boneName: string, bill: number) => void;
  onCrashSettled: () => void;
  characterId: string;
  grab: GrabType;
  tint: string | null;
  muscleTension: number;
  flipSignal: { kind: string; n: number };
  tauntSignal: { n: number };
  ledgeSignal: { n: number };
  ragdollRef: React.MutableRefObject<RagdollPhysics | null>;
  activeSpot: StuntSpot;
  virtualInput: { x: number; y: number; jump: boolean; sprint: boolean };
  // Self-building layer (Spawn-style, boss order 2026-12-14)
  layout: SpotLayout;
  buildMode: boolean;
  placing: PieceType | null;
  selectedId: string | null;
  onPlacePiece: (x: number, y: number, z: number) => void;
  onSelectPiece: (id: string | null) => void;
  onMovePiece: (id: string, x: number, y: number, z: number) => void;
  onMeat: (snap: MeatSnapshot) => void;
  gestureSignal: { name: string; n: number };
  pushOffSignal: { n: number };
  // Wave 2 wiring (Muse Fringe)
  onWave2Hud?: (hud: any) => void;
  onVehicleChange?: (v: VehicleType) => void;
}

export const GameCanvas: React.FC<GameCanvasProps> = ({
  vehicle,
  currentPose,
  isBailed,
  isSlowMo,
  onBailChange,
  onPoseChange,
  onStatsUpdate,
  onBoneImpact,
  onCrashSettled,
  characterId,
  grab,
  tint,
  muscleTension,
  flipSignal,
  tauntSignal,
  ledgeSignal,
  ragdollRef,
  activeSpot,
  virtualInput,
  layout,
  buildMode,
  placing,
  selectedId,
  onPlacePiece,
  onSelectPiece,
  onMovePiece,
  onMeat,
  gestureSignal,
  pushOffSignal,
  onWave2Hud,
  onVehicleChange,
}) => {
  // Live prop refs: the animation loop is created once, so it must read the
  // CURRENT props through refs — reading the props directly in the loop kept
  // the first-render values forever, which made the slow-mo toggle, vehicle
  // switcher, pose buttons and mobile joystick silently dead.
  const slowMoRef = useRef(isSlowMo); slowMoRef.current = isSlowMo;
  const vehicleRef = useRef(vehicle); vehicleRef.current = vehicle;
  const poseRef = useRef(currentPose); poseRef.current = currentPose;
  const virtualInputRef = useRef(virtualInput); virtualInputRef.current = virtualInput;
  const bailedPropRef = useRef(isBailed); bailedPropRef.current = isBailed;
  const crashSettledRef = useRef(onCrashSettled); crashSettledRef.current = onCrashSettled;
  const grabRef = useRef(grab); grabRef.current = grab;
  const flipSignalRef = useRef(flipSignal); flipSignalRef.current = flipSignal;
  const tauntSignalRef = useRef(tauntSignal); tauntSignalRef.current = tauntSignal;
  const ledgeSignalRef = useRef(ledgeSignal); ledgeSignalRef.current = ledgeSignal;
  const tensionRef = useRef(muscleTension); tensionRef.current = muscleTension;
  const characterRef = useRef<CharacterModel | null>(null);
  const tintRef = useRef(tint); tintRef.current = tint;
  const layoutRef = useRef(layout); layoutRef.current = layout;
  const buildModeRef = useRef(buildMode); buildModeRef.current = buildMode;
  const placingRef = useRef(placing); placingRef.current = placing;
  const selectedRef = useRef(selectedId); selectedRef.current = selectedId;
  const onPlaceRef = useRef(onPlacePiece); onPlaceRef.current = onPlacePiece;
  const onSelectRef = useRef(onSelectPiece); onSelectRef.current = onSelectPiece;
  const onMoveRef = useRef(onMovePiece); onMoveRef.current = onMovePiece;
  const onMeatRef = useRef(onMeat); onMeatRef.current = onMeat;
  const gestureRef = useRef(gestureSignal); gestureRef.current = gestureSignal;
  const pushOffRef = useRef(pushOffSignal); pushOffRef.current = pushOffSignal;
  const onWave2HudRef = useRef(onWave2Hud); onWave2HudRef.current = onWave2Hud;
  const onVehicleChangeRef = useRef(onVehicleChange); onVehicleChangeRef.current = onVehicleChange;
  // Eye-check Dec 26 (Muse Fringe): activeSpot was an effect dependency, so
  // picking a spot tore down and rebuilt the ENTIRE scene/renderer/ragdoll
  // (multi-second hitch, drop-in respawn raced the rebuild and could land
  // back at the crane). Live ref like every other prop; arena props swap
  // in-loop, App respawns at the picked spot.
  const activeSpotRef = useRef(activeSpot); activeSpotRef.current = activeSpot;
  const trickQueueRef = useRef<string>('');

  const containerRef = useRef<HTMLDivElement>(null);
  const worldRef = useRef<StuntWorld | null>(null);
  const destructiblesRef = useRef<DestructiblesManager | null>(null);

  // Keyboard input state
  const keysRef = useRef<{ [key: string]: boolean }>({});
  // phi is measured from straight overhead: 0.35 was a near-top-down view
  // that made the rider a black sliver. Gameplay sits at 1.15 (~24 deg
  // above horizontal, readable third person); builder overview at 0.78.
  const cameraAngleRef = useRef({ theta: 0, phi: 1.15, distance: 7.5 });
  const ledgeKeyRef = useRef(false);
  const isPointerDownRef = useRef(false);
  const prevPointerRef = useRef({ x: 0, y: 0 });

  useEffect(() => {
    const def = CHARACTERS.find(c => c.id === characterId) ?? CHARACTERS[0];
    if (characterRef.current && characterRef.current.group.parent) {
      characterRef.current.group.parent.remove(characterRef.current.group);
    }
    const model = new CharacterModel();
    characterRef.current = model;
    let cancelled = false;
    model.load(def).then(() => {
      if (cancelled) return;
      if (model.ready) {
        model.setTint(tintRef.current);
        if (ragdollRef.current) ragdollRef.current.setDummyVisible(false);
        (window as any).__bb = { driver: model, ragdoll: ragdollRef.current };
      }
    });
    return () => { cancelled = true; };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [characterId]);

  useEffect(() => {
    if (characterRef.current && characterRef.current.ready) {
      characterRef.current.setTint(tint);
    }
  }, [tint]);

  useEffect(() => {
    if (!containerRef.current) return;

    // 1. Setup Three.js Scene, Camera, Renderer
    const width = containerRef.current.clientWidth;
    const height = containerRef.current.clientHeight;

    const scene = new THREE.Scene();
    const camera = new THREE.PerspectiveCamera(65, width / height, 0.1, 500);

    let renderer: THREE.WebGLRenderer;
    try {
      renderer = new THREE.WebGLRenderer({ antialias: true, powerPreference: 'high-performance' });
    } catch (e) {
      // No WebGL (old phone / blocked GPU): menu must still show, never blank.
      console.error('[Breakbones] WebGL unavailable:', e);
      return;
    }
    renderer.setSize(width, height);
    renderer.setPixelRatio(Math.min(window.devicePixelRatio, 2));
    renderer.shadowMap.enabled = true;
    renderer.shadowMap.type = THREE.PCFSoftShadowMap;
    renderer.toneMapping = THREE.ACESFilmicToneMapping;
    renderer.toneMappingExposure = 1.1;

    containerRef.current.replaceChildren(renderer.domElement);

    // 2. Build World, Ragdoll, Destructibles
    const world = new StuntWorld(scene);
    worldRef.current = world;

    const builder = new BuilderWorld();
    scene.add(builder.group);
    try {
      builder.setLayout(layoutRef.current, (x, z) => world.getTerrainHeight(x, z));
    } catch (e) {
      console.error('[Breakbones] builder layout failed, continuing without it:', e);
    }
    let builtLayout: SpotLayout = layoutRef.current;
    const scoring = new MeatScoring();
    const wave2 = createWave2Session(); // Wave 2 loop/HUD/camera wiring
    let prevObjectsBroken = 0;
    const ringsHit = new Set<string>();
    let wasBailed = false;
    let launcherCooldown = 0;

    const destructibles = new DestructiblesManager();
    let arenaId = activeSpotRef.current.id;
    destructibles.setArena(arenaId); // Wave 3 arena-distinct chair/cage/pins
    destructiblesRef.current = destructibles;
    const theater = createTheater(3600); // Wave 3 replay recorder/player
    const nearMiss = createNearMiss();   // Wave 3 near-miss routing state
    let nearMissFlash = 0;
    scene.add(destructibles.group);

    const ragdoll = new RagdollPhysics();
    ragdollRef.current = ragdoll;
    scene.add(ragdoll.meshGroup);

    // The real character model (loaded by the effect above) joins this scene;
    // poll briefly because the load is async and may finish after this setup.
    const attachTimer = setInterval(() => {
      const m = characterRef.current;
      if (m && m.ready && !m.group.parent) {
        scene.add(m.group);
        ragdoll.setDummyVisible(false);
        clearInterval(attachTimer);
      }
    }, 250);
    setTimeout(() => clearInterval(attachTimer), 20000);

    // Initial Spawn
    const spawnVec = new THREE.Vector3(...activeSpotRef.current.spawnPosition);
    ragdoll.resetTo(spawnVec, activeSpotRef.current.spawnRotation,
      (x, z) => world.getTerrainHeight(x, z),
      [...world.colliders, ...builder.colliders, ...destructibles.objects.map(o => o.collider)]);

    // 3. Particle System for Dust & Debris
    const particleCount = 200;
    const particleGeom = new THREE.BufferGeometry();
    const particlePositions = new Float32Array(particleCount * 3);
    const particleVelocities = new Float32Array(particleCount * 3);
    for (let i = 0; i < particleCount * 3; i++) {
      particlePositions[i] = 0;
      particleVelocities[i] = 0;
    }
    particleGeom.setAttribute('position', new THREE.BufferAttribute(particlePositions, 3));
    const particleMat = new THREE.PointsMaterial({
      color: 0xfbbf24,
      size: 0.25,
      transparent: true,
      opacity: 0.8,
    });
    const particleSystem = new THREE.Points(particleGeom, particleMat);
    scene.add(particleSystem);

    const emitParticlesAt = (pos: THREE.Vector3) => {
      const positions = particleGeom.attributes.position.array as Float32Array;
      for (let i = 0; i < 20; i++) {
        const idx = Math.floor(Math.random() * particleCount) * 3;
        positions[idx] = pos.x + (Math.random() - 0.5) * 0.5;
        positions[idx + 1] = pos.y + (Math.random() - 0.5) * 0.5;
        positions[idx + 2] = pos.z + (Math.random() - 0.5) * 0.5;
        particleVelocities[idx] = (Math.random() - 0.5) * 12;
        particleVelocities[idx + 1] = Math.random() * 8 + 2;
        particleVelocities[idx + 2] = (Math.random() - 0.5) * 12;
      }
      particleGeom.attributes.position.needsUpdate = true;
    };

    // 4. Keyboard Event Listeners
    const onKeyDown = (e: KeyboardEvent) => {
      keysRef.current[e.code] = true;

      // Space to Jump
      if (e.code === 'Space' && !ragdoll.isBailed) {
        // Handled in frame loop
      }

      // 'B' or 'KeyB' to Trigger Bail
      if (e.code === 'KeyB') {
        ragdoll.triggerBail();
        onBailChange(true);
      }

      // 'KeyR' to Respawn
      if (e.code === 'KeyR') {
        const spawn = new THREE.Vector3(...activeSpotRef.current.spawnPosition);
        ragdoll.resetTo(spawn, activeSpotRef.current.spawnRotation,
          (x, z) => world.getTerrainHeight(x, z),
          [...world.colliders, ...builder.colliders, ...destructibles.objects.map(o => o.collider)]);
        snapCamera = true;
        onBailChange(false);
      }

      // 1-0 for Mid-Air Poses
      if (ragdoll.isBailed) {
        if (e.code === 'Digit1') onPoseChange('cannonball');
        if (e.code === 'Digit2') onPoseChange('spread_eagle');
        if (e.code === 'Digit3') onPoseChange('torpedo');
        if (e.code === 'Digit4') onPoseChange('judo_kick');
        if (e.code === 'Digit5') onPoseChange('flying_squirrel');
        if (e.code === 'Digit6') onPoseChange('meat_hook');
        if (e.code === 'Digit7') onPoseChange('coffin');
        if (e.code === 'Digit8') onPoseChange('superman');
        if (e.code === 'Digit9') onPoseChange('starfish');
        if (e.code === 'Digit0') onPoseChange('tuck');
      }

      // Flips & parkour moves. On the bike in the air, flips rotate bike +
      // rider together (landing alignment decides the crash); bailed, they
      // rotate the falling body as before.
      const bikeAir = ragdoll.vehicle === 'bmx' && !ragdoll.isBailed && !ragdoll.bike.grounded;
      if (e.code === 'KeyF') bikeAir ? ragdoll.startBikeFlip('frontflip') : ragdoll.startFlip('frontflip');
      if (e.code === 'KeyV') bikeAir ? ragdoll.startBikeFlip('backflip') : ragdoll.startFlip('backflip');
      if (e.code === 'KeyC') bikeAir ? ragdoll.startBikeFlip('barrel_roll') : ragdoll.startFlip('barrel_roll');
      if (e.code === 'KeyX') bikeAir ? ragdoll.startBikeFlip('cork') : ragdoll.startFlip('cork');
      // Bike air grabs (1/2/3 while riding airborne; poses own digits when bailed)
      if (bikeAir) {
        if (e.code === 'Digit1') ragdoll.setBikeGrab('one_hand');
        if (e.code === 'Digit2') ragdoll.setBikeGrab('seat_grab');
        if (e.code === 'Digit3') ragdoll.setBikeGrab('tire_grab');
        if (e.code === 'Digit0') ragdoll.setBikeGrab('none');
      }
      if (e.code === 'KeyG') { if (ragdoll.isBailed) ragdoll.startDiveRoll(); else ragdoll.startGainer(); }
      if (e.code === 'KeyH') ledgeKeyRef.current = true;
      if (e.code === 'KeyT' && characterRef.current) characterRef.current.startTaunt();
      // Wave 2: J/K/L skate tricks, O skateboard, P pogo, U unicycle,
      // Y parkour foot, N camera mode (Wave 1 camera cycle).
      if (e.code === 'KeyJ') trickQueueRef.current = 'kickflip';
      if (e.code === 'KeyK') trickQueueRef.current = 'heelflip';
      if (e.code === 'KeyL') trickQueueRef.current = 'shoveit';
      if (e.code === 'KeyO') onVehicleChangeRef.current?.('skateboard');
      if (e.code === 'KeyP') onVehicleChangeRef.current?.('pogo');
      if (e.code === 'KeyU') onVehicleChangeRef.current?.('unicycle');
      if (e.code === 'KeyY') onVehicleChangeRef.current?.('foot');
      if (e.code === 'KeyN') trickQueueRef.current = '__camera__';
      // Wave 3 theater: M replay toggle, ,/. scrub while replaying
      if (e.code === 'KeyM') trickQueueRef.current = '__theater__';
      if (e.code === 'Comma') trickQueueRef.current = '__scrub_back__';
      if (e.code === 'Period') trickQueueRef.current = '__scrub_fwd__';
    };

    const onKeyUp = (e: KeyboardEvent) => {
      keysRef.current[e.code] = false;
    };

    window.addEventListener('keydown', onKeyDown);
    window.addEventListener('keyup', onKeyUp);

    // 5. Pointer / Touch Orbit Camera Listeners
    const dom = renderer.domElement;
    // Build-mode pointer state: tap to place, drag a piece to move it
    // (ghost previews the destination, commit on release), drag empty
    // space to orbit. Live edits, no reload — the Spawn trick, ours.
    const raycaster = new THREE.Raycaster();
    let buildDrag: { id: string; type: PieceType; x: number; y: number; z: number } | null = null;
    let downAt = { x: 0, y: 0 };
    let ghostPoint: { x: number; y: number; z: number } | null = null;
    const groundPoint = (e: PointerEvent) => {
      const r = dom.getBoundingClientRect();
      const ndc = new THREE.Vector2(((e.clientX - r.left) / r.width) * 2 - 1, -((e.clientY - r.top) / r.height) * 2 + 1);
      raycaster.setFromCamera(ndc, camera);
      const hitId = builder.pick(raycaster);
      const piece = hitId ? layoutRef.current.pieces.find(pc => pc.id === hitId) : undefined;
      const plane = new THREE.Plane(new THREE.Vector3(0, 1, 0), 0);
      const pt = new THREE.Vector3();
      if (!raycaster.ray.intersectPlane(plane, pt)) return null;
      let y = world.getTerrainHeight(pt.x, pt.z);
      if (piece && (piece.type === 'platform' || piece.type === 'ledge')) {
        y = Math.max(y, piece.y + PIECE_SIZE[piece.type].h * piece.scale);
      }
      return { x: pt.x, y, z: pt.z, hitId };
    };
    const onPointerDown = (e: PointerEvent) => {
      isPointerDownRef.current = true;
      prevPointerRef.current = { x: e.clientX, y: e.clientY };
      downAt = { x: e.clientX, y: e.clientY };
      if (buildModeRef.current && !placingRef.current) {
        const g = groundPoint(e);
        if (g?.hitId) {
          const piece = layoutRef.current.pieces.find(pc => pc.id === g.hitId);
          if (piece) {
            onSelectRef.current(piece.id);
            buildDrag = { id: piece.id, type: piece.type, x: piece.x, y: piece.y, z: piece.z };
          }
        } else {
          onSelectRef.current(null);
        }
      }
    };

    const onPointerMove = (e: PointerEvent) => {
      if (buildModeRef.current && placingRef.current) {
        const g = groundPoint(e);
        if (g) { ghostPoint = g; builder.setGhost(placingRef.current, g.x, g.y, g.z, 0); }
      }
      if (!isPointerDownRef.current) return;
      if (buildModeRef.current && buildDrag) {
        const g = groundPoint(e);
        if (g) {
          buildDrag.x = g.x; buildDrag.z = g.z;
          builder.setGhost(buildDrag.type, g.x, buildDrag.y, g.z, 0);
        }
        return;
      }
      const dx = e.clientX - prevPointerRef.current.x;
      const dy = e.clientY - prevPointerRef.current.y;
      prevPointerRef.current = { x: e.clientX, y: e.clientY };
      cameraAngleRef.current.theta -= dx * 0.006;
      cameraAngleRef.current.phi = Math.max(0.15, Math.min(1.45, cameraAngleRef.current.phi + dy * 0.006));
    };

    const onPointerUp = (e: PointerEvent) => {
      isPointerDownRef.current = false;
      if (!buildModeRef.current) return;
      const moved = Math.hypot(e.clientX - downAt.x, e.clientY - downAt.y);
      if (placingRef.current && moved < 12) {
        const g = groundPoint(e) ?? ghostPoint;
        if (g) onPlaceRef.current(g.x, g.y, g.z);
      } else if (buildDrag && moved >= 6) {
        onMoveRef.current(buildDrag.id, buildDrag.x, buildDrag.y, buildDrag.z);
      }
      buildDrag = null;
      builder.setGhost(null, 0, 0, 0, 0);
    };

    dom.addEventListener('pointerdown', onPointerDown);
    window.addEventListener('pointermove', onPointerMove);
    window.addEventListener('pointerup', onPointerUp);

    // 6. Resize Observer
    const handleResize = () => {
      if (!containerRef.current) return;
      const w = containerRef.current.clientWidth;
      const h = containerRef.current.clientHeight;
      camera.aspect = w / h;
      camera.updateProjectionMatrix();
      renderer.setSize(w, h);
    };
    window.addEventListener('resize', handleResize);

    // 7. Animation Loop
    let animId: number;
    let lastTime = performance.now();
    let prevBrokenCount = 0;
    let prevSlowMoBursts = 0;
    let slowMoUntil = 0;
    let resultsFired = false;
    let lastFlipN = 0;
    let lastTauntN = 0;
    let lastLedgeN = 0;
    let lastGestureN = 0;
    let lastPushOffN = 0;
    let snapCamera = true;
    let wasBuildMode = buildModeRef.current;

    let frameErrorLogged = false;
    // Eye-check Dec 26 (Muse Fringe): HUD React state was set every frame
    // (meat card + wave2 HUD + stats), re-rendering the whole App tree at
    // render rate and starving physics on weak GPUs. 10 Hz is plenty for
    // numbers; physics/render stay per-frame.
    let lastHudAt = 0;
    const animate = (time: number) => {
      animId = requestAnimationFrame(animate);
      try {

      const rawDt = (time - lastTime) / 1000;
      lastTime = time;

      // Bullet Time: manual toggle (0.25x) OR an automatic burst on every
      // bone break (Hall of Meat style — the big hit hangs in the air).
      if (ragdoll.slowMoBursts > prevSlowMoBursts) {
        prevSlowMoBursts = ragdoll.slowMoBursts;
        slowMoUntil = time + 1100;
      }
      const inBurst = time < slowMoUntil;
      const dtScale = slowMoRef.current ? 0.25 : inBurst ? 0.22 : 1;
      const dt = Math.min(rawDt, 0.05) * dtScale;

      // Collect Input (Keyboard + Mobile Virtual Joystick)
      const vi = virtualInputRef.current;
      let inputX = vi.x;
      let inputY = vi.y;
      let jump = vi.jump || keysRef.current['Space'] || false;
      let sprint = vi.sprint || keysRef.current['ShiftLeft'] || false;

      if (keysRef.current['KeyA'] || keysRef.current['ArrowLeft']) inputX -= 1;
      if (keysRef.current['KeyD'] || keysRef.current['ArrowRight']) inputX += 1;
      if (keysRef.current['KeyW'] || keysRef.current['ArrowUp']) inputY += 1;
      if (keysRef.current['KeyS'] || keysRef.current['ArrowDown']) inputY -= 1;
      let inputYaw = 0;
      if (keysRef.current['KeyQ']) inputYaw += 1;
      if (keysRef.current['KeyE']) inputYaw -= 1;

      // Player muscle-tension (limp <-> stiff) feeds the active ragdoll
      ragdoll.muscleTension = tensionRef.current;

      // HUD move signals (flips / taunt / ledge grab), fired once per tap
      if (flipSignalRef.current.n !== lastFlipN) {
        lastFlipN = flipSignalRef.current.n;
        const kind = flipSignalRef.current.kind;
        if (kind === 'gainer') ragdoll.startGainer();
        else if (kind === 'diveroll') ragdoll.startDiveRoll();
        else if (kind === 'bike_grab_one_hand') ragdoll.setBikeGrab('one_hand');
        else if (kind === 'bike_grab_seat') ragdoll.setBikeGrab('seat_grab');
        else if (kind === 'bike_grab_tire') ragdoll.setBikeGrab('tire_grab');
        else if (kind && ragdoll.vehicle === 'bmx' && !ragdoll.isBailed && !ragdoll.bike.grounded) ragdoll.startBikeFlip(kind as never);
        else if (kind) ragdoll.startFlip(kind as never);
      }
      if (tauntSignalRef.current.n !== lastTauntN) {
        lastTauntN = tauntSignalRef.current.n;
        if (characterRef.current) characterRef.current.startTaunt();
      }
      if (ledgeSignalRef.current.n !== lastLedgeN || ledgeKeyRef.current) {
        lastLedgeN = ledgeSignalRef.current.n;
        ledgeKeyRef.current = false;
        ragdoll.tryLedgeGrab([...world.colliders, ...builder.colliders, ...destructibles.objects.map(o => o.collider)]);
      }

      // Sync vehicle & pose props to ragdoll (via live refs — see top)
      ragdoll.setVehicle(vehicleRef.current);
      ragdoll.setPose(poseRef.current);

      // Combine world colliders and destructible colliders
      const allColliders = [
        ...world.colliders,
        ...builder.colliders,
        ...destructibles.objects.map(o => o.collider),
      ];

      // Self-building layer: live-rebuild pieces when layout changes
      if (builtLayout !== layoutRef.current) {
        builtLayout = layoutRef.current;
        builder.setLayout(builtLayout, (x, z) => world.getTerrainHeight(x, z));
        // Regenerated spot = new framing; snap instead of lerping the
        // camera through the world tower (black-void frames en route).
        if (buildModeRef.current) snapCamera = true;
      }
      builder.setSelected(buildModeRef.current ? selectedRef.current : null);
      builder.update(time / 1000);
      if (!buildModeRef.current && placingRef.current) builder.setGhost(null, 0, 0, 0, 0);

      // Gesture + push-off signals from HUD
      if (gestureRef.current.n !== lastGestureN) {
        lastGestureN = gestureRef.current.n;
        ragdoll.setGesture(gestureRef.current.name);
        scoring.addGesture(gestureRef.current.name);
      }
      if (pushOffRef.current.n !== lastPushOffN) {
        lastPushOffN = pushOffRef.current.n;
        const h = ragdoll.characterHeading;
        const fwd = { x: -Math.sin(h), z: -Math.cos(h) };
        const right = { x: -fwd.z, z: fwd.x };
        const dx = fwd.x * vi.y + right.x * vi.x;
        const dz = fwd.z * vi.y + right.z * vi.x;
        if (ragdoll.pushOff(dx, dz)) scoring.refreshCombo();
      }

      // Keep-falling combo holds settle/get-up/results until card closes
      ragdoll.holdSettle = ragdoll.isBailed && !scoring.snapshot().closed;

      // Update Ragdoll Physics (frozen while building — world edits live)
      const queuedTrick = trickQueueRef.current;
      trickQueueRef.current = '';
      // Wave 3 theater controls (M toggle, ,/. scrub)
      if (queuedTrick === '__theater__') {
        if (theater.playing) theaterPause(theater);
        else { theater.playhead = 0; theaterPlay(theater); }
      }
      if (theater.playing && queuedTrick === '__scrub_back__')
        theaterScrub(theater, theater.playhead - 1);
      if (theater.playing && queuedTrick === '__scrub_fwd__')
        theaterScrub(theater, theater.playhead + 1);
      if (theater.playing) {
        // Playback drives the body; live physics paused until M exits.
        const frame = theaterStep(theater, Math.min(rawDt, 0.05));
        if (frame) ragdoll.applyReplayFrame(frame);
      } else if (!buildModeRef.current) ragdoll.update(
        dt,
        { x: inputX, y: inputY, jump, sprint, yaw: inputYaw,
          trick: queuedTrick && !queuedTrick.startsWith('__') ? queuedTrick : undefined },
        (x, z) => world.getTerrainHeight(x, z),
        allColliders
      );
      // Wave 3 theater recording (live play only, 20 Hz snapshots)
      if (!theater.playing && !buildModeRef.current) theaterRecord(theater, dt, {
        pos: ragdoll.characterPos, vel: ragdoll.characterVel,
        heading: ragdoll.characterHeading, vehicle: ragdoll.vehicle,
        bailed: ragdoll.isBailed, pose: poseRef.current,
      });
      // Wave 3 near-miss: closest collider clearance at speed -> whoosh
      nearMissFlash = Math.max(0, nearMissFlash - dt);
      if (!theater.playing && !ragdoll.isBailed) {
        let clearance = Infinity;
        for (const c of allColliders) {
          if ((c as any).isBroken) continue;
          const d = aabbClearance(ragdoll.characterPos, c.center, c.size);
          if (d < clearance) clearance = d;
        }
        const nm = (stepNearMiss as any)(nearMiss, dt, { vehicle: ragdoll.vehicle,
          speed: ragdoll.characterVel.length(), clearance,
          contact: ragdoll.contactNow, bailed: ragdoll.isBailed });
        if (nm.fired) { soundEngine.playNearMiss(nm.level); nearMissFlash = 0.9; }
      }

      // Hall of Meat four-bucket card + keep-falling combo feed
      const objectsBroken = destructibles.objects.filter(o => o.isBroken).length;
      if (objectsBroken > prevObjectsBroken) {
        for (let i = prevObjectsBroken; i < objectsBroken; i++) scoring.addObjectBreak('SMASHED IT');
        prevObjectsBroken = objectsBroken;
      }
      if (ragdoll.isBailed && !wasBailed) ringsHit.clear();
      wasBailed = ragdoll.isBailed;
      // Target rings: fly through one mid-bail for Objects points
      if (ragdoll.isBailed) {
        for (const pc of layoutRef.current.pieces) {
          if (pc.type !== 'ring' || ringsHit.has(pc.id)) continue;
          const cy = pc.y + PIECE_SIZE.ring.h * pc.scale * 0.5;
          const d = Math.hypot(ragdoll.characterPos.x - pc.x, ragdoll.characterPos.y - cy, ragdoll.characterPos.z - pc.z);
          if (d < 1.6 * pc.scale) { ringsHit.add(pc.id); scoring.addObjectBreak('THROUGH THE RING', 1500); }
        }
      }
      // Launcher pads fire the rider along the piece facing
      launcherCooldown = Math.max(0, launcherCooldown - dt);
      if (!ragdoll.isBailed && ragdoll.isGrounded && launcherCooldown <= 0) {
        for (const pc of layoutRef.current.pieces) {
          if (pc.type !== 'launcher') continue;
          if (Math.abs(ragdoll.characterPos.x - pc.x) < 1.6 * pc.scale &&
              Math.abs(ragdoll.characterPos.z - pc.z) < 1.6 * pc.scale &&
              Math.abs(ragdoll.characterPos.y - pc.y) < 2.2) {
            const dir = new THREE.Vector3(0, 0, -1).applyAxisAngle(new THREE.Vector3(0, 1, 0), pc.rotY);
            ragdoll.characterVel.addScaledVector(dir, 17);
            ragdoll.characterVel.y = Math.max(ragdoll.characterVel.y, 11.5);
            ragdoll.isGrounded = false;
            launcherCooldown = 1.2;
            break;
          }
        }
      }
      const meatSnap = scoring.update(dt, {
        bailed: ragdoll.isBailed,
        airborne: ragdoll.isBailed && !ragdoll.contactNow,
        contact: ragdoll.contactNow,
        speed: ragdoll.characterVel.length(),
        bill: ragdoll.totalHospitalBill,
        brokenCount: ragdoll.getBrokenCount(),
        pose: ragdoll.currentPose,
        rotations: ragdoll.rotationsCount,
        flightDist: ragdoll.totalFlightDist,
      });
      const hudDue = time - lastHudAt > 100;
      if (hudDue) { lastHudAt = time; onMeatRef.current(meatSnap); }

      // Drive the real GLB character from the physics body
      if (characterRef.current && characterRef.current.ready) {
        if (!characterRef.current.group.parent) {
          scene.add(characterRef.current.group);
          ragdoll.setDummyVisible(false);
        }
        characterRef.current.drive(ragdoll, poseRef.current, grabRef.current, dt, time / 1000);
      }

      // Spot picked in menu: swap chair/cage/pin placements to that arena
      if (arenaId !== activeSpotRef.current.id) {
        arenaId = activeSpotRef.current.id;
        destructibles.setArena(arenaId);
      }
      // Update Destructibles & Traffic
      destructibles.update(dt);

      // Sound Engine continuous ambient cues
      const currentSpeed = ragdoll.characterVel.length();
      soundEngine.setSpeedSounds(currentSpeed, !ragdoll.isGrounded, ragdoll.vehicle);
      // Wave 2 session: Wave 1 camera (bail-cam/speed FOV) + sound route
      // law + HUD snapshot, fed from the live ragdoll every frame.
      wave2.skate = ragdoll.wave2Skate;
      const w2 = stepWave2Session(wave2, Math.max(dt, 0.0001), {
        vehicle: ragdoll.vehicle,
        pos: ragdoll.characterPos, vel: ragdoll.characterVel,
        heading: ragdoll.characterHeading,
        grounded: ragdoll.isGrounded, bailed: ragdoll.isBailed,
        speed: currentSpeed, trick: ragdoll.wave2Trick,
        balance: ragdoll.vehicle === 'unicycle' ? ragdoll.unicycle.balance
          : ragdoll.vehicle === 'pogo' ? ragdoll.pogo.lean : 0,
        compression: ragdoll.vehicle === 'pogo' ? ragdoll.pogo.compression
          : ragdoll.wave2Skate.charge,
      }, { cycleCamera: queuedTrick === '__camera__' });
      soundEngine.applySoundRoute(ragdoll.vehicle, currentSpeed, ragdoll.isGrounded, ragdoll.isBailed);
      if (hudDue) onWave2HudRef.current?.({ ...w2.hud,
        // Wave 3 HUD fields: theater, near-miss, arena, loose-gear contacts
        theater: theater.playing
          ? `REPLAY ${theater.playhead.toFixed(1)}/${theaterDuration(theater).toFixed(1)}s (,/. scrub, M exit)`
          : theater.frames.length > 20 ? 'M = theater replay' : '',
        nearMiss: nearMissFlash > 0 ? 'NEAR MISS!' : '',
        arena: activeSpotRef.current.name, gearContacts: ragdoll.gearContacts,
      });
      if (Math.abs(camera.fov - w2.camera.fov) > 0.05) {
        camera.fov += (w2.camera.fov - camera.fov) * 0.12;
        camera.updateProjectionMatrix();
      }
      // Bail-cam: Wave 1 orbit widens the boom while bailed.
      if (ragdoll.isBailed && !buildModeRef.current) {
        cameraAngleRef.current.theta += dt * 0.35;
      }

      // Check for new bone fractures
      const brokenCount = ragdoll.getBrokenCount();
      if (brokenCount > prevBrokenCount) {
        emitParticlesAt(ragdoll.characterPos);
        const lastImpact = ragdoll.impactEvents[ragdoll.impactEvents.length - 1];
        if (lastImpact) {
          onBoneImpact(lastImpact.boneName, lastImpact.bill);
        }
        prevBrokenCount = brokenCount;
      }

      // Check if ragdoll bailed automatically on hard impact
      if (ragdoll.isBailed && !bailedPropRef.current) {
        onBailChange(true);
      }

      // Get-up completed by the active-ragdoll layer: back to standing play
      if (ragdoll.justStoodUp) {
        ragdoll.justStoodUp = false;
        resultsFired = false;
        onBailChange(false);
      }

      // Crash over and the body is down for the count: open the results /
      // hospital-bill screen once per bail (retry = Respawn in that screen)
      if (ragdoll.isDownForCount && !resultsFired) {
        resultsFired = true;
        crashSettledRef.current();
      }
      if (!ragdoll.isBailed) {
        resultsFired = false;
      }

      // Send telemetry stats up to React HUD (10 Hz, see lastHudAt)
      if (hudDue) onStatsUpdate({
        speed: currentSpeed,
        airTime: ragdoll.currentAirTime,
        flightDist: ragdoll.totalFlightDist,
        hospitalBill: ragdoll.totalHospitalBill,
        brokenCount,
        score: ragdoll.bailScore,
        multiplier: ragdoll.scoreMultiplier,
        rotations: ragdoll.rotationsCount,
        isContact: ragdoll.contactNow,
      });

      // Update Particles
      const pPositions = particleGeom.attributes.position.array as Float32Array;
      for (let i = 0; i < particleCount; i++) {
        const idx = i * 3;
        particleVelocities[idx + 1] -= 18 * dt; // gravity
        pPositions[idx] += particleVelocities[idx] * dt;
        pPositions[idx + 1] += particleVelocities[idx + 1] * dt;
        pPositions[idx + 2] += particleVelocities[idx + 2] * dt;

        if (pPositions[idx + 1] < 0) {
          pPositions[idx + 1] = -100; // hide below ground
        }
      }
      particleGeom.attributes.position.needsUpdate = true;

      // 8. Smooth Camera Tracking
      // Mode transitions set the framing angle outright (drag can still
      // orbit after); distance eases with a frame-rate-independent factor.
      const cam = cameraAngleRef.current;
      if (buildModeRef.current !== wasBuildMode) {
        wasBuildMode = buildModeRef.current;
        // Set distance outright too: easing from overview 58 to gameplay
        // 7.5 takes seconds on a slow phone, leaving the rider a speck.
        // Builder theta is diagonal so the spot line reads across frame
        // instead of foreshortening behind the world tower.
        cam.phi = buildModeRef.current ? 0.78 : 1.15;
        cam.theta = buildModeRef.current ? 0.85 : 0;
        cam.distance = buildModeRef.current ? 42 : 6.2;
        snapCamera = true;
      }
      const ease = 1 - Math.exp(-3.2 * Math.min(rawDt, 0.05));
      const targetPos = ragdoll.characterPos.clone();
      if (buildModeRef.current) {
        // Builder overview: frame the whole spot from its bounds, not the
        // rider. (The old code lerped distance toward 34, then the
        // unconditional bailed/not-bailed branch below overwrote it toward
        // 6/7.5 in the same frame — builder camera sat inside the deck.)
        const pieces = layoutRef.current.pieces;
        let wantDist = 34;
        if (pieces.length) {
          // Frame the START of the line (spawn, looking down the run):
          // the spot centroid sits inside the world tower's footprint,
          // so centroid framing filled the screen with tower, not spot.
          const spawn = pieces.find(pc => pc.type === 'spawn') ?? pieces[0];
          targetPos.set(spawn.x, spawn.y + 1.5, spawn.z - 9);
          wantDist = camera.aspect < 1 ? 44 : 33;
        }
        cam.distance = THREE.MathUtils.lerp(cam.distance, wantDist, ease);
      } else if (ragdoll.isBailed) {
        // Tumble camera - follow torso with high action angle
        targetPos.y += 0.5;
        cam.distance = THREE.MathUtils.lerp(cam.distance, 6, ease);
      } else {
        targetPos.y += 1.1;
        cam.distance = THREE.MathUtils.lerp(cam.distance, 6.2, ease);
      }

      const theta = ragdoll.isBailed ? cameraAngleRef.current.theta : ragdoll.characterHeading + cameraAngleRef.current.theta;
      const phi = cameraAngleRef.current.phi;
      const dist = cameraAngleRef.current.distance;

      const camX = targetPos.x + dist * Math.sin(phi) * Math.sin(theta);
      const camY = targetPos.y + dist * Math.cos(phi);
      const camZ = targetPos.z + dist * Math.sin(phi) * Math.cos(theta);

      const desiredCam = new THREE.Vector3(camX, Math.max(0.6, camY), camZ);
      // Camera collision: ray from the target out along the boom; if a
      // collider (or the terrain) blocks it, pull the camera in front of
      // the blocker instead of clipping through walls/floor.
      const boom = desiredCam.clone().sub(targetPos);
      const boomLen = boom.length();
      const boomDir = boom.clone().normalize();
      let allowed = boomLen;
      // Builder overview camera intentionally sits outside the spot:
      // boom collision would drag it back inside/under a deck.
      const boomColliders: Array<{ isBroken?: boolean; center: THREE.Vector3; size: THREE.Vector3 }> =
        buildModeRef.current ? [] : [...world.colliders, ...builder.colliders];
      for (const c of boomColliders) {
        if (c.isBroken) continue;
        const hx = c.size.x / 2 + 0.25, hy = c.size.y / 2 + 0.25, hz = c.size.z / 2 + 0.25;
        let tmin = 0, tmax = boomLen;
        let hit = true;
        const axes: Array<[number, number, number, number]> = [
          [targetPos.x, boomDir.x, c.center.x - hx, c.center.x + hx],
          [targetPos.y, boomDir.y, c.center.y - hy, c.center.y + hy],
          [targetPos.z, boomDir.z, c.center.z - hz, c.center.z + hz],
        ];
        for (const [o, d, lo, hi] of axes) {
          if (Math.abs(d) < 0.00001) { if (o < lo || o > hi) { hit = false; break; } }
          else {
            let t1 = (lo - o) / d, t2 = (hi - o) / d;
            if (t1 > t2) { const tt = t1; t1 = t2; t2 = tt; }
            tmin = Math.max(tmin, t1); tmax = Math.min(tmax, t2);
            if (tmin > tmax) { hit = false; break; }
          }
        }
        if (hit && tmin > 0.3 && tmin < allowed) allowed = tmin;
      }
      // Terrain along the boom (sampled)
      for (let i = 1; i <= 6; i++) {
        const t = (i / 6) * allowed;
        const px = targetPos.x + boomDir.x * t;
        const py = targetPos.y + boomDir.y * t;
        const pz = targetPos.z + boomDir.z * t;
        if (py < world.getTerrainHeight(px, pz) + 0.45) { allowed = Math.max(1.1, t - boomLen / 6); break; }
      }
      allowed = Math.max(1.1, allowed - 0.15);
      const finalCam = targetPos.clone().addScaledVector(boomDir, allowed);
      const camFloor = world.getTerrainHeight(finalCam.x, finalCam.z) + 0.5;
      finalCam.y = Math.max(finalCam.y, camFloor, 0.5);
      if (snapCamera || camera.position.distanceTo(finalCam) > 25) {
        camera.position.copy(finalCam);
        snapCamera = false;
      } else {
        camera.position.lerp(finalCam, 0.18);
      }
      camera.lookAt(targetPos);

      // Render Scene
      renderer.render(scene, camera);
      } catch (e) {
        // One bad frame must never blank the game (2026-12-14).
        if (!frameErrorLogged) { frameErrorLogged = true; console.error('[Breakbones] frame error:', e); }
      }
    };

    animId = requestAnimationFrame(animate);

    return () => {
      cancelAnimationFrame(animId);
      window.removeEventListener('keydown', onKeyDown);
      window.removeEventListener('keyup', onKeyUp);
      dom.removeEventListener('pointerdown', onPointerDown);
      window.removeEventListener('pointermove', onPointerMove);
      window.removeEventListener('pointerup', onPointerUp);
      window.removeEventListener('resize', handleResize);
      renderer.dispose();
    };
  }, []); // once: props read live via refs (see activeSpotRef)

  return (
    <div
      ref={containerRef}
      className="w-full h-full relative cursor-grab active:cursor-grabbing overflow-hidden touch-none"
    />
  );
};
