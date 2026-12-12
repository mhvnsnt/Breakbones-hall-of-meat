import React, { useEffect, useRef, useState } from 'react';
import * as THREE from 'three';
import { RagdollPhysics } from '../physics/ragdoll';
import { StuntWorld, STUNT_SPOTS } from '../game/stuntWorld';
import { DestructiblesManager } from '../physics/destructibles';
import { VehicleType, RagdollPose, StuntSpot, Challenge, GrabType } from '../types/game';
import { CharacterModel, CHARACTERS } from '../character/characterModel';
import { soundEngine } from '../audio/soundEngine';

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

  const containerRef = useRef<HTMLDivElement>(null);
  const worldRef = useRef<StuntWorld | null>(null);
  const destructiblesRef = useRef<DestructiblesManager | null>(null);

  // Keyboard input state
  const keysRef = useRef<{ [key: string]: boolean }>({});
  const cameraAngleRef = useRef({ theta: 0, phi: 0.35, distance: 7 });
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

    const renderer = new THREE.WebGLRenderer({ antialias: true, powerPreference: 'high-performance' });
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

    const destructibles = new DestructiblesManager();
    destructiblesRef.current = destructibles;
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
    const spawnVec = new THREE.Vector3(...activeSpot.spawnPosition);
    ragdoll.resetTo(spawnVec, activeSpot.spawnRotation,
      (x, z) => world.getTerrainHeight(x, z),
      [...world.colliders, ...destructibles.objects.map(o => o.collider)]);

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
        const spawn = new THREE.Vector3(...activeSpot.spawnPosition);
        ragdoll.resetTo(spawn, activeSpot.spawnRotation,
          (x, z) => world.getTerrainHeight(x, z),
          [...world.colliders, ...destructibles.objects.map(o => o.collider)]);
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
    };

    const onKeyUp = (e: KeyboardEvent) => {
      keysRef.current[e.code] = false;
    };

    window.addEventListener('keydown', onKeyDown);
    window.addEventListener('keyup', onKeyUp);

    // 5. Pointer / Touch Orbit Camera Listeners
    const dom = renderer.domElement;
    const onPointerDown = (e: PointerEvent) => {
      // If clicking directly on canvas (not on HUD)
      isPointerDownRef.current = true;
      prevPointerRef.current = { x: e.clientX, y: e.clientY };
    };

    const onPointerMove = (e: PointerEvent) => {
      if (!isPointerDownRef.current) return;
      const dx = e.clientX - prevPointerRef.current.x;
      const dy = e.clientY - prevPointerRef.current.y;
      prevPointerRef.current = { x: e.clientX, y: e.clientY };

      cameraAngleRef.current.theta -= dx * 0.006;
      cameraAngleRef.current.phi = Math.max(0.1, Math.min(Math.PI / 2.1, cameraAngleRef.current.phi + dy * 0.006));
    };

    const onPointerUp = () => {
      isPointerDownRef.current = false;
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
    let snapCamera = true;

    const animate = (time: number) => {
      animId = requestAnimationFrame(animate);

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
        ragdoll.tryLedgeGrab([...world.colliders, ...destructibles.objects.map(o => o.collider)]);
      }

      // Sync vehicle & pose props to ragdoll (via live refs — see top)
      ragdoll.setVehicle(vehicleRef.current);
      ragdoll.setPose(poseRef.current);

      // Combine world colliders and destructible colliders
      const allColliders = [
        ...world.colliders,
        ...destructibles.objects.map(o => o.collider),
      ];

      // Update Ragdoll Physics
      ragdoll.update(
        dt,
        { x: inputX, y: inputY, jump, sprint, yaw: inputYaw },
        (x, z) => world.getTerrainHeight(x, z),
        allColliders
      );

      // Drive the real GLB character from the physics body
      if (characterRef.current && characterRef.current.ready) {
        if (!characterRef.current.group.parent) {
          scene.add(characterRef.current.group);
          ragdoll.setDummyVisible(false);
        }
        characterRef.current.drive(ragdoll, poseRef.current, grabRef.current, dt, time / 1000);
      }

      // Update Destructibles & Traffic
      destructibles.update(dt);

      // Sound Engine continuous ambient cues
      const currentSpeed = ragdoll.characterVel.length();
      soundEngine.setSpeedSounds(currentSpeed, !ragdoll.isGrounded, ragdoll.vehicle);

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

      // Send telemetry stats up to React HUD
      onStatsUpdate({
        speed: currentSpeed,
        airTime: ragdoll.currentAirTime,
        flightDist: ragdoll.totalFlightDist,
        hospitalBill: ragdoll.totalHospitalBill,
        brokenCount,
        score: ragdoll.bailScore,
        multiplier: ragdoll.scoreMultiplier,
        rotations: ragdoll.rotationsCount,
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
      const targetPos = ragdoll.characterPos.clone();
      if (ragdoll.isBailed) {
        // Tumble camera - follow torso with high action angle
        targetPos.y += 0.5;
        cameraAngleRef.current.distance = THREE.MathUtils.lerp(cameraAngleRef.current.distance, 6, 0.05);
      } else {
        targetPos.y += 1.3;
        cameraAngleRef.current.distance = THREE.MathUtils.lerp(cameraAngleRef.current.distance, 7.5, 0.05);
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
      for (const c of world.colliders) {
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
  }, [activeSpot]);

  return (
    <div
      ref={containerRef}
      className="w-full h-full relative cursor-grab active:cursor-grabbing overflow-hidden touch-none"
    />
  );
};
