import * as THREE from 'three';
import type { BikeGrabType, FlipType } from '../types/game';

/**
 * BIKES mode — our own two-wheel physics + bike model (boss order
 * 2026-12-12: build now, do not wait for RustRepublic).
 *
 * Design patterns studied (no code copied): X-Moto (GPL, lean/flip/crash
 * rules) and OpenRacer (GPL, rider-ejection crash design) in
 * from_repos/study_only/. Everything below is original code written for
 * Breakbones' existing controller/ragdoll contract:
 *  - the rider IS ragdoll.characterPos/Vel/Heading; the bike owns speed,
 *    steer, lean, pitch/roll in the air, crank and grab state;
 *  - a crash is reported as an event and RagdollPhysics turns it into the
 *    normal Hall of Meat bail (13 poses + hospital bill) — the bike then
 *    tumbles away on its own;
 *  - the character driver reads grip/pedal/seat world points from here so
 *    hands stay on the bars and feet stay on the pedals.
 *
 * Coordinate convention matches the rest of the game: heading 0 faces -Z,
 * forward = (-sin h, 0, -cos h), characterPos.y is the ground contact.
 */

// ---- Bike geometry (metres, BMX-ish proportions) ----
export const BIKE = {
  wheelRadius: 0.33,
  wheelbase: 1.06, // rear axle z=+0.53, front axle z=-0.53 (forward is -Z)
  bbHeight: 0.30, // bottom bracket (crank centre) height
  bbZ: 0.06,
  seatHeight: 0.78,
  seatZ: 0.24,
  barHeight: 1.02,
  barZ: -0.42,
  barHalfWidth: 0.31,
  crankLength: 0.17,
};

export interface BikeInput {
  x: number; // joystick/keys: -1 left .. 1 right (steer / air roll)
  y: number; // -1 brake/reverse .. 1 pedal (air: pitch lean)
  jump: boolean; // bunny hop (edge handled by caller state)
  sprint: boolean; // pedal harder / higher top speed
}

export type BikeEvent =
  | { type: 'hop' }
  | { type: 'land'; impact: number }
  | { type: 'crash'; reason: 'bad_landing' | 'endo' | 'loop_out'; impulse: THREE.Vector3 };

const GRAV = 25; // matches standing-state gravity in ragdoll.ts
const clamp = THREE.MathUtils.clamp;
const lerp = THREE.MathUtils.lerp;

export class BikeController {
  // Longitudinal state
  speed = 0; // signed m/s along heading
  steer = 0; // front-wheel steer angle, rad
  lean = 0; // bike+rider roll into the turn, rad (+ = lean right)
  pitch = 0; // air pitch, rad (+ = nose up / looping back)
  roll = 0; // air roll, rad (barrel)
  pitchVel = 0;
  rollVel = 0;
  crankAngle = 0;
  wheelSpin = 0;
  grounded = true;
  airTime = 0;
  standing = 0; // 0 seated .. 1 standing on pedals (hop / hard pedal / air)
  grab: BikeGrabType = 'none';
  private hopArmed = true;
  private flipPitchLeft = 0; // remaining scripted flip rotation, rad (signed)
  private flipRollLeft = 0;
  private wasGrounded = true;

  reset() {
    this.speed = 0; this.steer = 0; this.lean = 0;
    this.pitch = 0; this.roll = 0; this.pitchVel = 0; this.rollVel = 0;
    this.crankAngle = 0; this.grounded = true; this.airTime = 0;
    this.standing = 0; this.grab = 'none';
    this.flipPitchLeft = 0; this.flipRollLeft = 0; this.wasGrounded = true;
  }

  /** Air flip on the bike (rider stays on). Landing alignment decides crash. */
  startFlip(kind: FlipType) {
    if (this.grounded) return;
    const TAU = Math.PI * 2;
    if (kind === 'backflip') this.flipPitchLeft = TAU;
    else if (kind === 'frontflip') this.flipPitchLeft = -TAU;
    else if (kind === 'barrel_roll' || kind === 'sideflip') this.flipRollLeft = TAU;
    else if (kind === 'cork') { this.flipPitchLeft = -TAU; this.flipRollLeft = TAU * 0.5; }
  }

  get flipping() { return this.flipPitchLeft !== 0 || this.flipRollLeft !== 0; }

  /**
   * Step the bike. Mutates pos/vel/heading (the ragdoll's character state)
   * and returns events for the caller (sound, crash -> bail).
   */
  update(
    dt: number,
    input: BikeInput,
    pos: THREE.Vector3,
    vel: THREE.Vector3,
    headingRef: { value: number },
    terrainHeightFn: (x: number, z: number) => number,
  ): BikeEvent[] {
    const events: BikeEvent[] = [];
    const heading = headingRef.value;
    const fwd = new THREE.Vector3(-Math.sin(heading), 0, -Math.cos(heading));
    const groundY = terrainHeightFn(pos.x, pos.z);
    this.wasGrounded = this.grounded;
    this.grounded = pos.y <= groundY + 0.02 && vel.y <= 0.01;

    if (this.grounded) {
      pos.y = groundY;
      this.airTime = 0;
      // Slope pitch: sample terrain ahead/behind the contact patch.
      const aheadY = terrainHeightFn(pos.x + fwd.x * 0.8, pos.z + fwd.z * 0.8);
      const behindY = terrainHeightFn(pos.x - fwd.x * 0.8, pos.z - fwd.z * 0.8);
      const slopePitch = Math.atan2(aheadY - behindY, 1.6);
      this.pitch = lerp(this.pitch, slopePitch, 1 - Math.exp(-10 * dt));
      this.roll = lerp(this.roll, 0, 1 - Math.exp(-10 * dt));
      this.pitchVel = 0; this.rollVel = 0;
      this.flipPitchLeft = 0; this.flipRollLeft = 0;

      // --- Pedal / brake ---
      const topSpeed = input.sprint ? 16.5 : 13;
      if (input.y > 0.05) {
        // Pedal power curve: strong off the line, fading to top speed.
        const drive = 7.5 * Math.max(0, 1 - this.speed / topSpeed) * input.y;
        this.speed += drive * dt;
        this.crankAngle += dt * (2.2 + Math.abs(this.speed) * 0.55) * input.y;
      } else if (input.y < -0.05) {
        if (this.speed > 0.4) {
          this.speed += input.y * 11 * dt; // brake (both wheels)
        } else {
          this.speed = Math.max(-2.2, this.speed + input.y * 3.5 * dt); // pedal back
          this.crankAngle += dt * 2.0 * input.y;
        }
      }
      // Slope gravity + rolling resistance + aero drag
      this.speed += -Math.sin(slopePitch) * GRAV * 0.55 * dt;
      this.speed *= Math.max(0, 1 - 0.05 * dt);
      this.speed -= Math.sign(this.speed) * this.speed * this.speed * 0.0022 * dt;
      if (Math.abs(this.speed) < 0.03 && Math.abs(input.y) <= 0.05) this.speed = 0;

      // --- Steering: speed-sensitive lock, bicycle-model heading rate ---
      const maxSteer = lerp(0.62, 0.13, clamp(Math.abs(this.speed) / 14, 0, 1));
      const steerTarget = clamp(input.x, -1, 1) * maxSteer;
      this.steer = lerp(this.steer, steerTarget, 1 - Math.exp(-9 * dt));
      const yawRate = (this.speed / BIKE.wheelbase) * Math.tan(this.steer);
      headingRef.value -= yawRate * dt;

      // --- Lean: the bike leans into the turn like a real two-wheeler ---
      const curvature = Math.tan(this.steer) / BIKE.wheelbase;
      const leanTarget = clamp(Math.atan((this.speed * this.speed * curvature) / GRAV), -0.75, 0.75);
      // At walking pace the rider counter-leans and steers under the mass.
      const lowSpeedBlend = clamp(Math.abs(this.speed) / 3, 0, 1);
      this.lean = lerp(this.lean, leanTarget * lowSpeedBlend, 1 - Math.exp(-6 * dt));

      // Standing to pedal hard / sprint
      const standTarget = input.sprint && input.y > 0.05 ? 1 : 0;
      this.standing = lerp(this.standing, standTarget, 1 - Math.exp(-5 * dt));

      // --- Bunny hop ---
      if (input.jump && this.hopArmed) {
        this.hopArmed = false;
        vel.y = 8.2; // ~1.35 m hop at g=25, ~0.66 s air
        this.grounded = false;
        this.standing = 1;
        events.push({ type: 'hop' });
      }
      if (!input.jump) this.hopArmed = true;

      vel.x = fwd.x * this.speed;
      vel.z = fwd.z * this.speed;
      if (this.grounded) vel.y = 0;
    } else {
      // --- Airborne: ballistic + rider pitch/roll authority ---
      this.airTime += dt;
      vel.y -= GRAV * dt;
      this.standing = lerp(this.standing, 1, 1 - Math.exp(-8 * dt));

      // Scripted flips run at a fixed rate (~0.62 s per rotation);
      // stick adds pitch/roll trim on top (lean back = pull up).
      const FLIP_RATE = (Math.PI * 2) / 0.62; // full flip fits inside a hop's airtime
      if (this.flipPitchLeft !== 0) {
        const step = Math.sign(this.flipPitchLeft) * Math.min(Math.abs(this.flipPitchLeft), FLIP_RATE * dt);
        this.pitch += step;
        this.flipPitchLeft -= step;
      }
      if (this.flipRollLeft !== 0) {
        const step = Math.sign(this.flipRollLeft) * Math.min(Math.abs(this.flipRollLeft), FLIP_RATE * dt);
        this.roll += step;
        this.flipRollLeft -= step;
      }
      this.pitchVel = lerp(this.pitchVel, clamp(input.y, -1, 1) * 1.9, 1 - Math.exp(-4 * dt));
      this.rollVel = lerp(this.rollVel, clamp(input.x, -1, 1) * 2.1, 1 - Math.exp(-4 * dt));
      if (!this.flipping) {
        this.pitch += this.pitchVel * dt;
        this.roll += this.rollVel * dt;
      }
      // Air steering still yaws the bike slowly (whip feel)
      headingRef.value -= input.x * 0.55 * dt * clamp(Math.abs(this.speed) / 8, 0.2, 1);
      this.lean = lerp(this.lean, 0, 1 - Math.exp(-3 * dt));
      this.steer = lerp(this.steer, clamp(input.x, -1, 1) * 0.35, 1 - Math.exp(-6 * dt));
      this.crankAngle += dt * 1.2; // pedals level out slowly
    }

    // Integrate position
    pos.addScaledVector(vel, dt);
    this.wheelSpin += (this.speed / BIKE.wheelRadius) * dt;

    // --- Touchdown ---
    const newGroundY = terrainHeightFn(pos.x, pos.z);
    if (!this.wasGrounded && pos.y <= newGroundY && vel.y < 0) {
      pos.y = newGroundY;
      const impact = -vel.y;
      const norm = (a: number) => Math.atan2(Math.sin(a), Math.cos(a));
      const pitchErr = Math.abs(norm(this.pitch));
      const rollErr = Math.abs(norm(this.roll));
      this.grab = 'none';
      if (impact > 17 || pitchErr > 1.0 || rollErr > 0.85) {
        const reason = pitchErr > 1.0 ? (norm(this.pitch) > 0 ? 'loop_out' : 'endo') : 'bad_landing';
        const impulse = fwd.clone().multiplyScalar(Math.max(2, this.speed * 0.55));
        impulse.y = 4.5;
        events.push({ type: 'crash', reason, impulse });
      } else {
        // Clean-ish landing: keep rolling, scrub speed by misalignment.
        this.speed *= clamp(1 - pitchErr * 0.35 - rollErr * 0.3, 0.35, 1);
        this.pitch = norm(this.pitch);
        this.roll = 0;
        this.grounded = true;
        vel.y = 0;
        events.push({ type: 'land', impact });
      }
    }
    return events;
  }

  /** World-space contact points for the character driver + mesh sync. */
  frame(pos: THREE.Vector3, heading: number) {
    const q = new THREE.Quaternion()
      .setFromAxisAngle(new THREE.Vector3(0, 1, 0), heading)
      .multiply(new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(1, 0, 0), -this.pitch))
      .multiply(new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(0, 0, 1), this.lean + this.roll));
    const at = (x: number, y: number, z: number) =>
      new THREE.Vector3(x, y, z).applyQuaternion(q).add(pos);
    const crankL = new THREE.Vector3(-0.11, BIKE.bbHeight + Math.sin(this.crankAngle) * BIKE.crankLength, BIKE.bbZ + Math.cos(this.crankAngle) * BIKE.crankLength);
    const crankR = new THREE.Vector3(0.11, BIKE.bbHeight - Math.sin(this.crankAngle) * BIKE.crankLength, BIKE.bbZ - Math.cos(this.crankAngle) * BIKE.crankLength);
    return {
      quaternion: q,
      gripL: at(-BIKE.barHalfWidth, BIKE.barHeight, BIKE.barZ),
      gripR: at(BIKE.barHalfWidth, BIKE.barHeight, BIKE.barZ),
      pedalL: crankL.applyQuaternion(q).add(pos),
      pedalR: crankR.applyQuaternion(q).add(pos),
      seat: at(0, BIKE.seatHeight, BIKE.seatZ),
      bb: at(0, BIKE.bbHeight, BIKE.bbZ),
      rearTire: at(0, BIKE.wheelRadius, BIKE.wheelbase / 2),
      frontTire: at(0, BIKE.wheelRadius, -BIKE.wheelbase / 2),
    };
  }
}

// ---------------------------------------------------------------------------
// Bike model — built to read as a real BMX at game distance: diamond frame
// tubes, spoked wheels with tires/rims/hubs, fork + bars + grips, seat,
// cranks/pedals/chainring/chain, pegs. Painted-metal + rubber + chrome.
// ---------------------------------------------------------------------------

export interface BikeMesh {
  group: THREE.Group;
  frontAssembly: THREE.Group; // fork + bars + front wheel (steers)
  wheelFront: THREE.Group;
  wheelRear: THREE.Group;
  crank: THREE.Group;
}

function tube(a: THREE.Vector3, b: THREE.Vector3, r: number, mat: THREE.Material): THREE.Mesh {
  const dir = b.clone().sub(a);
  const len = dir.length();
  const geom = new THREE.CylinderGeometry(r, r, len, 10);
  const mesh = new THREE.Mesh(geom, mat);
  mesh.position.copy(a).addScaledVector(dir, 0.5);
  mesh.quaternion.setFromUnitVectors(new THREE.Vector3(0, 1, 0), dir.normalize());
  mesh.castShadow = true;
  return mesh;
}

function buildWheel(mats: { tire: THREE.Material; chrome: THREE.Material; dark: THREE.Material }): THREE.Group {
  const wheel = new THREE.Group();
  const R = BIKE.wheelRadius;
  // Tire (torus in the YZ plane) + rim + hub + spokes
  const tire = new THREE.Mesh(new THREE.TorusGeometry(R - 0.035, 0.038, 12, 36), mats.tire);
  tire.rotation.y = Math.PI / 2;
  tire.castShadow = true;
  wheel.add(tire);
  const rim = new THREE.Mesh(new THREE.TorusGeometry(R - 0.075, 0.016, 8, 36), mats.chrome);
  rim.rotation.y = Math.PI / 2;
  wheel.add(rim);
  const hub = new THREE.Mesh(new THREE.CylinderGeometry(0.028, 0.028, 0.09, 10), mats.dark);
  hub.rotation.z = Math.PI / 2;
  wheel.add(hub);
  const spokeMat = mats.chrome;
  for (let i = 0; i < 16; i++) {
    const a = (i / 16) * Math.PI * 2;
    const rimPt = new THREE.Vector3((i % 2 === 0 ? 0.02 : -0.02), Math.sin(a) * (R - 0.075), Math.cos(a) * (R - 0.075));
    wheel.add(tube(new THREE.Vector3(0, 0, 0), rimPt, 0.0028, spokeMat));
  }
  return wheel;
}

export function buildBikeMesh(frameColor = 0xe11d48): BikeMesh {
  const paint = new THREE.MeshStandardMaterial({ color: frameColor, roughness: 0.32, metalness: 0.55 });
  const chrome = new THREE.MeshStandardMaterial({ color: 0xd4d4d8, roughness: 0.22, metalness: 0.9 });
  const dark = new THREE.MeshStandardMaterial({ color: 0x27272a, roughness: 0.55, metalness: 0.4 });
  const rubber = new THREE.MeshStandardMaterial({ color: 0x111113, roughness: 0.92, metalness: 0.0 });
  const mats = { tire: rubber, chrome, dark };

  const group = new THREE.Group();
  const R = BIKE.wheelRadius;
  const rearAxle = new THREE.Vector3(0, R, BIKE.wheelbase / 2);
  const frontAxle = new THREE.Vector3(0, R, -BIKE.wheelbase / 2);
  const bb = new THREE.Vector3(0, BIKE.bbHeight, BIKE.bbZ);
  const seatTop = new THREE.Vector3(0, BIKE.seatHeight - 0.04, BIKE.seatZ);
  const headTop = new THREE.Vector3(0, 0.92, -0.40);
  const headBot = new THREE.Vector3(0, 0.78, -0.44);

  // Diamond frame
  group.add(tube(bb, headBot, 0.021, paint)); // down tube
  group.add(tube(seatTop, headTop, 0.019, paint)); // top tube
  group.add(tube(bb, seatTop, 0.019, paint)); // seat tube
  group.add(tube(headBot, headTop, 0.024, paint)); // head tube
  for (const s of [-1, 1]) {
    group.add(tube(new THREE.Vector3(s * 0.035, bb.y, bb.z), new THREE.Vector3(s * 0.045, rearAxle.y, rearAxle.z), 0.011, paint)); // chain stays
    group.add(tube(new THREE.Vector3(s * 0.03, seatTop.y - 0.03, seatTop.z), new THREE.Vector3(s * 0.045, rearAxle.y, rearAxle.z), 0.010, paint)); // seat stays
  }

  // Seat post + saddle
  group.add(tube(seatTop, new THREE.Vector3(0, BIKE.seatHeight + 0.02, BIKE.seatZ + 0.02), 0.014, chrome));
  const saddle = new THREE.Mesh(new THREE.SphereGeometry(0.11, 14, 10), dark);
  saddle.scale.set(0.85, 0.32, 1.55);
  saddle.position.set(0, BIKE.seatHeight + 0.045, BIKE.seatZ + 0.03);
  saddle.castShadow = true;
  group.add(saddle);

  // Rear wheel + pegs
  const wheelRear = buildWheel(mats);
  wheelRear.position.copy(rearAxle);
  group.add(wheelRear);
  for (const s of [-1, 1]) {
    const peg = new THREE.Mesh(new THREE.CylinderGeometry(0.021, 0.021, 0.11, 10), dark);
    peg.rotation.z = Math.PI / 2;
    peg.position.set(s * 0.10, rearAxle.y, rearAxle.z);
    group.add(peg);
  }

  // Cranks, chainring, pedals, chain
  const crank = new THREE.Group();
  crank.position.copy(bb);
  const ring = new THREE.Mesh(new THREE.TorusGeometry(0.085, 0.008, 8, 28), dark);
  ring.rotation.y = Math.PI / 2;
  ring.position.x = 0.045;
  crank.add(ring);
  for (const s of [-1, 1]) {
    const arm = tube(
      new THREE.Vector3(s * 0.055, 0, 0),
      new THREE.Vector3(s * 0.085, s * BIKE.crankLength, 0),
      0.013, chrome,
    );
    crank.add(arm);
    const pedal = new THREE.Mesh(new THREE.BoxGeometry(0.09, 0.022, 0.11), dark);
    pedal.position.set(s * 0.11, s * BIKE.crankLength, 0);
    pedal.castShadow = true;
    pedal.name = s < 0 ? 'pedalL' : 'pedalR';
    crank.add(pedal);
  }
  group.add(crank);
  // Chain: two runs from ring to rear cog
  group.add(tube(new THREE.Vector3(0.045, bb.y + 0.085, bb.z), new THREE.Vector3(0.045, rearAxle.y + 0.035, rearAxle.z), 0.006, dark));
  group.add(tube(new THREE.Vector3(0.045, bb.y - 0.085, bb.z), new THREE.Vector3(0.045, rearAxle.y - 0.035, rearAxle.z), 0.006, dark));
  const cog = new THREE.Mesh(new THREE.TorusGeometry(0.035, 0.007, 8, 20), dark);
  cog.rotation.y = Math.PI / 2;
  cog.position.set(0.045, rearAxle.y, rearAxle.z);
  group.add(cog);

  // Front assembly (steers as one): fork, stem, bars, grips, front wheel
  const frontAssembly = new THREE.Group();
  frontAssembly.position.copy(headTop);
  const local = (p: THREE.Vector3) => p.clone().sub(headTop);
  for (const s of [-1, 1]) {
    frontAssembly.add(tube(local(new THREE.Vector3(s * 0.02, headBot.y, headBot.z)), local(new THREE.Vector3(s * 0.045, frontAxle.y, frontAxle.z)), 0.013, paint)); // fork blades
  }
  frontAssembly.add(tube(local(headTop), local(new THREE.Vector3(0, BIKE.barHeight, BIKE.barZ)), 0.016, chrome)); // stem
  // BMX bars: crossbar with rise + swept grips
  const barC = new THREE.Vector3(0, BIKE.barHeight, BIKE.barZ);
  for (const s of [-1, 1]) {
    const shoulder = new THREE.Vector3(s * 0.17, BIKE.barHeight + 0.015, BIKE.barZ);
    const gripEnd = new THREE.Vector3(s * BIKE.barHalfWidth, BIKE.barHeight - 0.01, BIKE.barZ + 0.05);
    frontAssembly.add(tube(local(barC), local(shoulder), 0.013, chrome));
    frontAssembly.add(tube(local(shoulder), local(gripEnd), 0.013, chrome));
    const grip = tube(
      local(new THREE.Vector3(s * (BIKE.barHalfWidth - 0.11), BIKE.barHeight - 0.004, BIKE.barZ + 0.032)),
      local(gripEnd),
      0.019, rubber,
    );
    frontAssembly.add(grip);
  }
  const wheelFront = buildWheel(mats);
  wheelFront.position.copy(local(frontAxle));
  frontAssembly.add(wheelFront);
  group.add(frontAssembly);

  return { group, frontAssembly, wheelFront, wheelRear, crank };
}
