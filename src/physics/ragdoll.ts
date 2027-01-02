import * as THREE from 'three';
import { BoneState, RagdollPose, ImpactEvent, VehicleType, FlipType, VaultType, BikeGrabType } from '../types/game';
import { BikeController, buildBikeMesh, BikeMesh } from '../game/bike';
import { soundEngine } from '../audio/soundEngine';
import { createSkate, stepSkate, createFlail, stepFlail, registerHit,
  createPogo, stepPogo, createUnicycle, stepUnicycle,
  evaluateParkourLanding, parkourWallKick } from '../chimera-wave2/breakbones-wave2.mjs';
import { selectEuphoriaBehavior, BEHAVIOR_TENSION } from '../skate-bases/euphoria-behaviors.mjs';
import { MODE_TUNING, createLooseGear, stepLooseGear, boxTriangles,
  pogoAnimPose, unicycleAnimPose } from '../chimera-wave3/breakbones-wave3.mjs';

export interface RagdollNode {
  name: string;
  boneId: string;
  pos: THREE.Vector3;
  prevPos: THREE.Vector3;
  vel: THREE.Vector3;
  acc: THREE.Vector3;
  mass: number;
  radius: number;
  isGrounded: boolean;
  /** Positional push-out applied by collision this substep. Excluded from
   *  the PBD velocity update: dividing a deep-penetration push-out (metres)
   *  by a 1/360 s substep was launching the body at thousands of m/s. */
  collisionCorrection: THREE.Vector3;
  /** Last contact normal this substep (zero = no contact). */
  contactNormal: THREE.Vector3;
}

export interface RagdollConstraint {
  nodeA: number;
  nodeB: number;
  restLength: number;
  stiffness: number;
  /** range constraints (joint limits): only enforce outside [min,max] */
  minLength?: number;
  maxLength?: number;
}

export interface Collider {
  type: 'box' | 'cylinder' | 'ramp' | 'destructible';
  center: THREE.Vector3;
  size: THREE.Vector3;
  onBreak?: () => void;
  isBroken?: boolean;
}

export const INITIAL_BONES: BoneState[] = [
  { id: 'skull', name: 'Cranial Skull & Concussion', category: 'head', isBroken: false, fractureType: 'none', damage: 0, cost: 42000, breakImpulse: 22 },
  { id: 'cervical', name: 'Cervical Neck Vertebrae', category: 'head', isBroken: false, fractureType: 'none', damage: 0, cost: 58000, breakImpulse: 20 },
  { id: 'ribcage', name: 'Sternum & 6 Broken Ribs', category: 'torso', isBroken: false, fractureType: 'none', damage: 0, cost: 18500, breakImpulse: 16 },
  { id: 'spine', name: 'Thoracic & Lumbar Spine', category: 'torso', isBroken: false, fractureType: 'none', damage: 0, cost: 75000, breakImpulse: 24 },
  { id: 'pelvis', name: 'Pelvic Ring & Sacrum', category: 'torso', isBroken: false, fractureType: 'none', damage: 0, cost: 38000, breakImpulse: 21 },
  { id: 'l_clavicle', name: 'Left Clavicle & Humerus', category: 'arms', isBroken: false, fractureType: 'none', damage: 0, cost: 14000, breakImpulse: 14 },
  { id: 'l_radius', name: 'Left Radius & Wrist (Displaced)', category: 'arms', isBroken: false, fractureType: 'none', damage: 0, cost: 9500, breakImpulse: 12 },
  { id: 'r_clavicle', name: 'Right Clavicle & Humerus', category: 'arms', isBroken: false, fractureType: 'none', damage: 0, cost: 14000, breakImpulse: 14 },
  { id: 'r_radius', name: 'Right Radius & Ulna Shatter', category: 'arms', isBroken: false, fractureType: 'none', damage: 0, cost: 9500, breakImpulse: 12 },
  { id: 'l_femur', name: 'Left Femur (Spiral Fracture)', category: 'legs', isBroken: false, fractureType: 'none', damage: 0, cost: 32000, breakImpulse: 20 },
  { id: 'l_tibia', name: 'Left Tibia & Compound Fibula', category: 'legs', isBroken: false, fractureType: 'none', damage: 0, cost: 18000, breakImpulse: 15 },
  { id: 'r_femur', name: 'Right Femur (Compound Fracture)', category: 'legs', isBroken: false, fractureType: 'none', damage: 0, cost: 32000, breakImpulse: 20 },
  { id: 'r_tibia', name: 'Right Tibia & Ankle Dislocation', category: 'legs', isBroken: false, fractureType: 'none', damage: 0, cost: 18000, breakImpulse: 15 },
];

export class RagdollPhysics {
  public nodes: RagdollNode[] = [];
  public constraints: RagdollConstraint[] = [];
  public bones: BoneState[] = JSON.parse(JSON.stringify(INITIAL_BONES));
  public isBailed: boolean = false;
  public currentPose: RagdollPose = 'none';
  public vehicle: VehicleType = 'foot';
  /** Euphoria-style active-ragdoll behavior (src/skate-bases/euphoria-behaviors.mjs). */
  public euphoriaBehavior: string = 'balance';

  // Standing / Parkour character controller state
  public characterPos: THREE.Vector3 = new THREE.Vector3(0, 5, 0);
  public characterVel: THREE.Vector3 = new THREE.Vector3(0, 0, 0);
  public characterHeading: number = 0; // angle in radians
  public isGrounded: boolean = false;
  public currentAirTime: number = 0;
  public totalFlightDist: number = 0;
  public bailStartPos: THREE.Vector3 = new THREE.Vector3();
  public impactEvents: ImpactEvent[] = [];
  public totalHospitalBill: number = 0;
  public bailScore: number = 0;
  public scoreMultiplier: number = 1.0;
  public bailTimer: number = 0;
  public rotationsCount: number = 0;
  private prevTorsoAngle: number = 0;

  // --- Active-ragdoll layer (pattern adapted from godot-active-ragdoll, MIT) ---
  // Muscles drive the physical body instead of it going fully limp: muscle
  // strength fades as a bone takes damage, the head is protected while falling,
  // arms reach for the ground, and a lightly-hurt body gets up on its own.
  public isSettled: boolean = false;       // body has come to rest on the ground
  public isDownForCount: boolean = false;  // settled AND too broken to get up -> results flow
  public justStoodUp: boolean = false;     // set for one frame when a get-up completes
  public slowMoBursts: number = 0;         // incremented on every bone break (bullet-time trigger)
  private settleTimer: number = 0;
  private getUpTimer: number = -1;         // -1 = not getting up
  private getUpFrom: THREE.Vector3[] = [];
  private getUpAnchor: THREE.Vector3 = new THREE.Vector3();
  private getUpHeading: number = 0;

  // --- Freedom controls (Hall of Meat body control, reimplemented in our own code) ---
  public muscleTension: number = 0.85;      // 0 = limp, 1 = stiff (player slider / - = keys)
  // --- Hall of Meat system layer (keep-falling combo / gestures) ---
  public contactNow: boolean = false;       // any node grounded while bailed (set in updateRagdollState)
  public holdSettle: boolean = false;       // combo still running: settle/get-up/down checks held, body keeps simulating
  public currentGesture: string = 'none';   // shaka/horns/wave/point/fist_pump hand targets over the pose
  private pushOffCooldown: number = 0;
  public poseHeldTime: number = 0;         // holding a pose through a break feeds the multiplier
  public lastBailType: 'board_bail' | 'foot_launch' | 'car_bail' | 'windshield' | 'bike_bail' | 'pogo_bail' | 'unicycle_bail' | 'parkour_bail' | 'auto' = 'auto';
  // BIKES mode (own two-wheel physics, src/game/bike.ts)
  public bike: BikeController = new BikeController();
  private bikeMesh: BikeMesh | null = null;
  private bikeTumbleVel: THREE.Vector3 = new THREE.Vector3();
  private bikeTumbleRot: THREE.Vector3 = new THREE.Vector3();
  private flipAxis: THREE.Vector3 | null = null;
  private flipSpeed: number = 0;
  private flipRemaining: number = 0;
  public diveRollArmed: boolean = false;   // dive/breakfall roll: faster get-up threshold
  public ledgeHold: { node: number; anchor: THREE.Vector3; timeLeft: number } | null = null;
  // Vault state (standing / parkour)
  public currentVault: VaultType | null = null;
  public vaultPhase: number = 0;
  private vaultTimer: number = -1;
  private vaultFrom: THREE.Vector3 = new THREE.Vector3();
  private vaultTo: THREE.Vector3 = new THREE.Vector3();
  private vaultPeak: number = 0;
  private vaultCycle: number = 0;
  // Waxline (MIT) skate push-stroke state
  private strokeTimer: number = 0;
  // Wave 2 (Muse Fringe): skate controls, flail/hit-reaction, pogo, unicycle
  public wave2Skate: any = createSkate();
  public wave2Flail: any = createFlail();
  public pogo: any = createPogo();
  public unicycle: any = createUnicycle();
  public wave2Trick: string = '';
  // Wave 3 (Muse Fringe): cloth/loose-gear strip + bespoke pogo/unicycle pose
  public looseGear: any = createLooseGear(7, 0.11, 0.035);
  public gearContacts: number = 0;
  private gearMesh: THREE.Points | null = null;
  private pogoMesh: THREE.Group | null = null;
  private unicycleMesh: THREE.Group | null = null;
  private prevJumpHeld: boolean = false;
  private wasAirborneSkate: boolean = false;
  private impactCooldown = new Map<number, number>(); // node idx -> time
  private simTime: number = 0;
  private lastColliders: Collider[] = [];
  private lastTerrainFn: ((x: number, z: number) => number) | null = null;

  /** 1 = fresh muscle, ~0.15 = shattered bone that can barely hold itself. */
  public muscleStrength(boneId: string): number {
    const b = this.bones.find(x => x.id === boneId);
    if (!b) return 1;
    return 1 - (b.damage / 100) * 0.85;
  }

  // Visual 3D group
  public meshGroup: THREE.Group = new THREE.Group();
  private boneMeshes: { [key: string]: THREE.Mesh } = {};
  private jointSpheres: THREE.Mesh[] = [];
  private vehicleMeshGroup: THREE.Group = new THREE.Group();

  constructor() {
    this.initRagdollSkeleton();
    this.create3DVisuals();
  }

  /**
   * Defines standard humanoid anatomical nodes & distances
   * 0: Head
   * 1: Neck/Chest
   * 2: Spine/Pelvis
   * 3: L Shoulder
   * 4: L Elbow/Hand
   * 5: R Shoulder
   * 6: R Elbow/Hand
   * 7: L Hip
   * 8: L Knee/Foot
   * 9: R Hip
   * 10: R Knee/Foot
   */
  private initRagdollSkeleton() {
    const mk = (name: string, boneId: string, x: number, y: number, z: number, mass: number, radius: number): RagdollNode => ({
      name, boneId,
      pos: new THREE.Vector3(x, y, z), prevPos: new THREE.Vector3(x, y, z),
      vel: new THREE.Vector3(), acc: new THREE.Vector3(), mass, radius, isGrounded: false,
      collisionCorrection: new THREE.Vector3(), contactNormal: new THREE.Vector3(),
    });
    // Proportions matched to the character models (shoulder width, limb
    // lengths) so physics and mesh agree — the old wide/long node spacing
    // was half the stretch problem. Elbows are real nodes now (11/12) so
    // arms bend at the elbow with joint limits instead of one rubber link.
    this.nodes = [
      mk('Head', 'skull', 0, 1.70, 0, 4.5, 0.15),          // 0
      mk('Chest', 'ribcage', 0, 1.34, 0, 18, 0.21),        // 1
      mk('Pelvis', 'pelvis', 0, 0.94, 0, 16, 0.19),        // 2
      mk('L Shoulder', 'l_clavicle', -0.24, 1.30, 0, 3, 0.11), // 3
      mk('L Hand', 'l_radius', -0.45, 0.80, 0.02, 2.2, 0.09),  // 4
      mk('R Shoulder', 'r_clavicle', 0.24, 1.30, 0, 3, 0.11),  // 5
      mk('R Hand', 'r_radius', 0.45, 0.80, 0.02, 2.2, 0.09),   // 6
      mk('L Knee', 'l_femur', -0.16, 0.50, 0.02, 6.5, 0.12),   // 7
      mk('L Foot', 'l_tibia', -0.17, 0.07, 0, 4.5, 0.10),      // 8
      mk('R Knee', 'r_femur', 0.16, 0.50, 0.02, 6.5, 0.12),    // 9
      mk('R Foot', 'r_tibia', 0.17, 0.07, 0, 4.5, 0.10),       // 10
      mk('L Elbow', 'l_clavicle', -0.40, 1.06, 0.05, 2.4, 0.09), // 11
      mk('R Elbow', 'r_clavicle', 0.40, 1.06, 0.05, 2.4, 0.09),  // 12
    ];

    // Distance links — RIGID bone lengths (stiffness ~1). The old solver
    // applied half-strength corrections scaled down further by muscle
    // tone, so bones visibly stretched under load; and pose code scaled
    // rest lengths x0.65/x1.15, literally shrinking/growing limbs.
    const addLink = (a: number, b: number, stiffness: number = 1) => {
      const dist = this.nodes[a].pos.distanceTo(this.nodes[b].pos);
      this.constraints.push({ nodeA: a, nodeB: b, restLength: dist, stiffness });
    };
    const addRange = (a: number, b: number, min: number, max: number, stiffness: number = 1) => {
      this.constraints.push({ nodeA: a, nodeB: b, restLength: max, stiffness, minLength: min, maxLength: max });
    };
    const L = (a: number, b: number) => this.nodes[a].pos.distanceTo(this.nodes[b].pos);

    addLink(0, 1);        // Head - Chest (neck)
    addLink(1, 2);        // Chest - Pelvis (spine)
    addLink(1, 3); addLink(1, 5);   // Chest - Shoulders
    addLink(3, 11); addLink(11, 4); // Upper arm / forearm L
    addLink(5, 12); addLink(12, 6); // Upper arm / forearm R
    addLink(2, 7); addLink(7, 8);   // Thigh / shin L
    addLink(2, 9); addLink(9, 10);  // Thigh / shin R
    addLink(3, 5, 0.9);   // Shoulder width
    addLink(3, 2, 0.55); addLink(5, 2, 0.55); // torso diagonals (soft)

    // JOINT LIMITS (range constraints): elbows/knees cannot hyperextend
    // past straight or fold through themselves; neck cannot fold flat;
    // hips/shoulders stay in anatomical range. This is the difference
    // between a simulation body and a floppy rubber doll.
    addRange(3, 4, 0.16, (L(3, 11) + L(11, 4)) * 0.995);   // elbow L
    addRange(5, 6, 0.16, (L(5, 12) + L(12, 6)) * 0.995);   // elbow R
    addRange(2, 8, 0.28, (L(2, 7) + L(7, 8)) * 0.995);     // knee L
    addRange(2, 10, 0.28, (L(2, 9) + L(9, 10)) * 0.995);   // knee R
    addRange(0, 2, 0.52, L(0, 2) * 1.02);                  // neck/spine fold limit
    addRange(3, 7, 0.35, 1.15); addRange(5, 9, 0.35, 1.15); // shoulder-hip
    addRange(7, 9, 0.14, 0.85);                            // knees apart/together
    addRange(11, 12, 0.2, 1.1);                            // elbows
  }

  private create3DVisuals() {
    this.meshGroup.clear();

    const skinMat = new THREE.MeshStandardMaterial({
      color: 0x38bdf8, // bright stunt suit — the old near-black read as a sliver
      roughness: 0.4,
      metalness: 0.2,
    });

    const suitMat = new THREE.MeshStandardMaterial({
      color: 0xe11d48, // Vibrant Hall of Meat stunt red
      roughness: 0.5,
      metalness: 0.1,
    });

    const helmetMat = new THREE.MeshStandardMaterial({
      color: 0xfacc15,
      roughness: 0.2,
      metalness: 0.8,
    });

    // Create limbs capsules
    this.constraints.forEach((c, idx) => {
      const geom = new THREE.CylinderGeometry(0.06, 0.06, c.restLength, 8);
      geom.translate(0, c.restLength / 2, 0);
      geom.rotateX(Math.PI / 2);
      const mesh = new THREE.Mesh(geom, idx < 2 ? suitMat : skinMat);
      mesh.castShadow = true;
      mesh.receiveShadow = true;
      this.boneMeshes[`link_${idx}`] = mesh;
      this.meshGroup.add(mesh);
    });

    // Joint spheres (Head, shoulders, knees, hands)
    this.nodes.forEach((n, i) => {
      const isHead = i === 0;
      const isTorso = i === 1 || i === 2;
      const geom = new THREE.SphereGeometry(n.radius, 12, 12);
      const mat = isHead ? helmetMat : isTorso ? suitMat : skinMat;
      const sphere = new THREE.Mesh(geom, mat);
      sphere.castShadow = true;
      sphere.receiveShadow = true;
      this.jointSpheres.push(sphere);
      this.meshGroup.add(sphere);
    });

    // Add Skate/Vehicle group
    this.buildVehicleMeshes();
    this.meshGroup.add(this.vehicleMeshGroup);
  }

  private buildVehicleMeshes() {
    this.vehicleMeshGroup.clear();

    // Skateboard
    const deckGeom = new THREE.BoxGeometry(0.32, 0.04, 0.95);
    const deckMat = new THREE.MeshStandardMaterial({ color: 0x18181b, roughness: 0.7 });
    const deckMesh = new THREE.Mesh(deckGeom, deckMat);
    deckMesh.position.set(0, 0.08, 0);
    deckMesh.name = 'deck';

    // Wheels
    const wheelGeom = new THREE.CylinderGeometry(0.04, 0.04, 0.05, 10);
    wheelGeom.rotateZ(Math.PI / 2);
    const wheelMat = new THREE.MeshStandardMaterial({ color: 0xfacc15, roughness: 0.3 }); // Bright yellow wheels
    const wheelPositions = [
      [-0.14, 0.04, 0.35],
      [0.14, 0.04, 0.35],
      [-0.14, 0.04, -0.35],
      [0.14, 0.04, -0.35],
    ];
    wheelPositions.forEach(p => {
      const w = new THREE.Mesh(wheelGeom, wheelMat);
      w.position.set(p[0], p[1], p[2]);
      deckMesh.add(w);
    });

    this.vehicleMeshGroup.add(deckMesh);

    // Real bike model (frame tubes, spoked wheels, bars, cranks) — shown
    // only in BIKES mode; the scaled deck placeholder is retired for bmx.
    this.bikeMesh = buildBikeMesh();
    this.bikeMesh.group.visible = false;
    this.vehicleMeshGroup.add(this.bikeMesh.group);

    // Wave 2 pogo stick: shaft, spring coil, foot pegs, handlebar, tip.
    const pogo = new THREE.Group(); pogo.name = 'pogo';
    const steel = new THREE.MeshStandardMaterial({ color: 0xb8c0cc, roughness: 0.35, metalness: 0.7 });
    const accent = new THREE.MeshStandardMaterial({ color: 0xe11d48, roughness: 0.5 });
    const shaft = new THREE.Mesh(new THREE.CylinderGeometry(0.025, 0.025, 1.05, 10), steel);
    shaft.position.y = 0.55; pogo.add(shaft);
    const coilPts: THREE.Vector3[] = [];
    for (let i = 0; i <= 60; i++) {
      const a = (i / 60) * Math.PI * 10;
      coilPts.push(new THREE.Vector3(Math.cos(a) * 0.07, 0.08 + (i / 60) * 0.34, Math.sin(a) * 0.07));
    }
    const coil = new THREE.Mesh(
      new THREE.TubeGeometry(new THREE.CatmullRomCurve3(coilPts), 90, 0.014, 6), accent);
    coil.name = 'pogoSpring'; pogo.add(coil);
    const peg = new THREE.Mesh(new THREE.BoxGeometry(0.42, 0.035, 0.12), accent);
    peg.position.y = 0.46; pogo.add(peg);
    const bar = new THREE.Mesh(new THREE.CylinderGeometry(0.02, 0.02, 0.52, 8), steel);
    bar.rotation.z = Math.PI / 2; bar.position.y = 1.08; pogo.add(bar);
    const tip = new THREE.Mesh(new THREE.CylinderGeometry(0.045, 0.06, 0.09, 10),
      new THREE.MeshStandardMaterial({ color: 0x18181b, roughness: 0.9 }));
    tip.position.y = 0.045; pogo.add(tip);
    pogo.visible = false; this.pogoMesh = pogo; this.vehicleMeshGroup.add(pogo);

    // Wave 2 unicycle: tire, rim, spokes, fork, seat, cranks/pedals.
    const uni = new THREE.Group(); uni.name = 'unicycle';
    const wheel = new THREE.Group(); wheel.name = 'uniWheel'; wheel.position.y = 0.34;
    const tire = new THREE.Mesh(new THREE.TorusGeometry(0.34, 0.045, 10, 28),
      new THREE.MeshStandardMaterial({ color: 0x18181b, roughness: 0.9 }));
    wheel.add(tire);
    const rim = new THREE.Mesh(new THREE.TorusGeometry(0.30, 0.015, 8, 28), steel);
    wheel.add(rim);
    for (let i = 0; i < 8; i++) {
      const spoke = new THREE.Mesh(new THREE.CylinderGeometry(0.006, 0.006, 0.60, 5), steel);
      spoke.rotation.z = (i / 8) * Math.PI; wheel.add(spoke);
    }
    uni.add(wheel);
    for (const sx of [-0.07, 0.07]) {
      const fork = new THREE.Mesh(new THREE.CylinderGeometry(0.018, 0.018, 0.62, 8), accent);
      fork.position.set(sx, 0.62, 0); uni.add(fork);
    }
    const seatPost = new THREE.Mesh(new THREE.CylinderGeometry(0.02, 0.02, 0.3, 8), steel);
    seatPost.position.y = 1.02; uni.add(seatPost);
    const seat = new THREE.Mesh(new THREE.BoxGeometry(0.16, 0.06, 0.30), accent);
    seat.position.y = 1.19; uni.add(seat);
    const crank = new THREE.Group(); crank.name = 'uniCrank'; crank.position.y = 0.34;
    for (const sx of [-0.13, 0.13]) {
      const pedal = new THREE.Mesh(new THREE.BoxGeometry(0.16, 0.03, 0.10),
        new THREE.MeshStandardMaterial({ color: 0x27272a, roughness: 0.8 }));
      pedal.position.set(sx, sx < 0 ? 0.17 : -0.17, 0); crank.add(pedal);
    }
    uni.add(crank);
    uni.visible = false; this.unicycleMesh = uni; this.vehicleMeshGroup.add(uni);
  }

  public setVehicle(type: VehicleType) {
    const switched = this.vehicle !== type;
    this.vehicle = type;
    this.vehicleMeshGroup.visible = type !== 'foot';
    if (this.bikeMesh) this.bikeMesh.group.visible = type === 'bmx';
    if (this.pogoMesh) this.pogoMesh.visible = type === 'pogo';
    if (this.unicycleMesh) this.unicycleMesh.visible = type === 'unicycle';
    if ((type === 'pogo' || type === 'unicycle') && switched) {
      const st = type === 'pogo' ? this.pogo : this.unicycle;
      st.pos = { x: this.characterPos.x, y: this.characterPos.y, z: this.characterPos.z };
      st.vel = { x: this.characterVel.x, y: 0, z: this.characterVel.z };
      st.heading = this.characterHeading;
      if (type === 'unicycle') { st.speed = Math.hypot(this.characterVel.x, this.characterVel.z); st.balance = 0.12; st.balanceVel = 0; }
      if (type === 'pogo') { st.grounded = this.isGrounded; st.bounces = 0; st.lean = 0; }
      soundEngine.playWave2Event(type === 'pogo' ? 'springBoing' : 'chainClick', type);
    }
    if (type === 'bmx' && switched) {
      this.bike.reset();
      this.bike.speed = Math.hypot(this.characterVel.x, this.characterVel.z);
    }

    // Modify vehicle visual appearance if cart (bike has its own model)
    const deck = this.vehicleMeshGroup.getObjectByName('deck') as THREE.Mesh;
    if (deck) {
      deck.visible = type === 'skateboard' || type === 'cart';
      if (type === 'cart') {
        deck.scale.set(2.0, 3.0, 1.8);
      } else {
        deck.scale.set(1, 1, 1);
      }
    }
  }

  /**
   * Triggers Hall of Meat Bail Mode!
   */
  public triggerBail(launchImpulse?: THREE.Vector3) {
    if (this.isBailed) return;
    this.isBailed = true;
    this.isSettled = false;
    this.isDownForCount = false;
    this.settleTimer = 0;
    this.getUpTimer = -1;
    this.bailStartPos.copy(this.characterPos);
    this.bailTimer = 0;
    this.scoreMultiplier = 1.0;
    this.rotationsCount = 0;
    this.prevTorsoAngle = 0;

    this.lastBailType = this.vehicle === 'cart' ? 'car_bail' : this.vehicle === 'bmx' ? 'bike_bail' : this.vehicle === 'skateboard' ? 'board_bail' : this.vehicle === 'pogo' ? 'pogo_bail' : this.vehicle === 'unicycle' ? 'unicycle_bail' : 'foot_launch';
    if (this.vehicle === 'bmx') {
      // Rider ejects, bike keeps its momentum and tumbles on its own.
      this.bikeTumbleVel.copy(this.characterVel).multiplyScalar(0.85);
      this.bikeTumbleVel.y = Math.max(this.bikeTumbleVel.y, 1.5);
      this.bikeTumbleRot.set((Math.random() - 0.5) * 9, (Math.random() - 0.5) * 6, (Math.random() - 0.5) * 9);
    }
    this.poseHeldTime = 0;
    this.contactNow = false;
    this.holdSettle = false;
    this.currentGesture = 'none';
    this.pushOffCooldown = 0;
    this.flipRemaining = 0;
    this.ledgeHold = null;
    this.diveRollArmed = false;

    soundEngine.playImpactThud(0.8);

    // Transfer standing velocity + impulse to all ragdoll nodes with jitter
    const baseVel = this.characterVel.clone();
    if (this.vehicle === 'cart') baseVel.y += 4.5; // bail OUT of the car: eject up and out
    if (launchImpulse) {
      baseVel.add(launchImpulse);
    }
    // Backstop: a bail never starts faster than a terminal-velocity fall.
    if (baseVel.length() > 60) baseVel.setLength(60);

    this.nodes.forEach(node => {
      const spread = new THREE.Vector3(
        (Math.random() - 0.5) * 1.4,
        (Math.random() - 0.5) * 1.0,
        (Math.random() - 0.5) * 1.4
      );
      node.vel.copy(baseVel).add(spread);
      node.prevPos.copy(node.pos).addScaledVector(node.vel, -1 / 60);
    });
  }

  /**
   * Resets character back to standing at a specific position
   */
  public resetTo(position: THREE.Vector3, heading: number = 0,
                 terrainHeightFn?: (x: number, z: number) => number,
                 colliders?: Collider[]) {
    this.isBailed = false;
    this.isSettled = false;
    this.isDownForCount = false;
    this.justStoodUp = false;
    this.settleTimer = 0;
    this.getUpTimer = -1;
    this.flipRemaining = 0;
    this.ledgeHold = null;
    this.currentVault = null;
    this.vaultTimer = -1;
    this.diveRollArmed = false;
    this.currentPose = 'none';
    this.contactNow = false;
    this.holdSettle = false;
    this.currentGesture = 'none';
    this.pushOffCooldown = 0;
    this.bike.reset();
    this.wave2Skate = createSkate();
    this.wave2Flail = createFlail();
    this.wave2Trick = '';
    this.pogo = createPogo(); this.unicycle = createUnicycle();
    this.pogo.pos = { x: position.x, y: position.y, z: position.z }; this.pogo.heading = heading;
    this.unicycle.pos = { x: position.x, y: position.y, z: position.z }; this.unicycle.heading = heading;
    this.characterPos.copy(position);
    // Snap spawn onto the surface actually under it (crane plank, stair
    // platform, plaza apron) instead of dropping through it on frame one.
    if (terrainHeightFn) {
      const g = this.groundHeightAt(position.x, position.z, position.y + 0.6, terrainHeightFn, colliders ?? []);
      if (g > -Infinity && position.y - g < 4) this.characterPos.y = g;
    }
    this.characterVel.set(0, 0, 0);
    this.characterHeading = heading;
    this.isGrounded = true;
    this.currentAirTime = 0;
    this.totalFlightDist = 0;
    this.bailScore = 0;
    this.totalHospitalBill = 0;
    this.scoreMultiplier = 1.0;
    this.impactEvents = [];
    this.bones = JSON.parse(JSON.stringify(INITIAL_BONES));

    // Align all nodes relative to character position
    const rot = new THREE.Matrix4().makeRotationY(heading);
    this.nodes.forEach(n => {
      n.pos.addVectors(this.characterPos, this.getStandingNodeOffset(n.name).applyMatrix4(rot));
      n.prevPos.copy(n.pos);
      n.vel.set(0, 0, 0);
      n.acc.set(0, 0, 0);
      n.isGrounded = false;
    });

    this.updateMeshTransforms();
  }

  private getInitialNodeOffset(name: string): THREE.Vector3 {
    switch (name) {
      case 'Head': return new THREE.Vector3(0, 1.70, 0);
      case 'Chest': return new THREE.Vector3(0, 1.34, 0);
      case 'Pelvis': return new THREE.Vector3(0, 0.94, 0);
      case 'L Shoulder': return new THREE.Vector3(-0.24, 1.30, 0);
      case 'L Elbow': return new THREE.Vector3(-0.40, 1.06, 0.05);
      case 'L Hand': return new THREE.Vector3(-0.45, 0.80, 0.02);
      case 'R Shoulder': return new THREE.Vector3(0.24, 1.30, 0);
      case 'R Elbow': return new THREE.Vector3(0.40, 1.06, 0.05);
      case 'R Hand': return new THREE.Vector3(0.45, 0.80, 0.02);
      case 'L Knee': return new THREE.Vector3(-0.16, 0.50, 0.02);
      case 'L Foot': return new THREE.Vector3(-0.17, 0.07, 0);
      case 'R Knee': return new THREE.Vector3(0.16, 0.50, 0.02);
      case 'R Foot': return new THREE.Vector3(0.17, 0.07, 0);
      default: return new THREE.Vector3(0, 1, 0);
    }
  }

  /** Standing offsets per vehicle so feet plant on the board / in the cart
   *  instead of clipping through it (board runs fore-aft under the feet). */
  private getStandingNodeOffset(name: string): THREE.Vector3 {
    const o = this.getInitialNodeOffset(name);
    if (this.vehicle === 'skateboard') {
      if (name === 'L Foot') o.set(-0.02, 0.16, -0.30);
      if (name === 'R Foot') o.set(0.02, 0.16, 0.30);
      if (name === 'L Knee') o.set(-0.10, 0.52, -0.22);
      if (name === 'R Knee') o.set(0.10, 0.52, 0.22);
      if (name === 'Pelvis') o.y = 0.90;
    } else if (this.vehicle === 'pogo') {
      if (name === 'L Foot') o.set(-0.16, 0.50, 0);
      if (name === 'R Foot') o.set(0.16, 0.50, 0);
      if (name === 'L Knee') o.set(-0.18, 0.78, -0.08);
      if (name === 'R Knee') o.set(0.18, 0.78, -0.08);
      if (name === 'Pelvis') o.y = 1.08;
      if (name === 'Chest') o.y = 1.46;
      if (name === 'Head') o.y = 1.82;
      if (name === 'L Hand') o.set(-0.24, 1.10, 0);
      if (name === 'R Hand') o.set(0.24, 1.10, 0);
    } else if (this.vehicle === 'unicycle') {
      if (name === 'Pelvis') o.y = 1.24;
      if (name === 'Chest') o.y = 1.62;
      if (name === 'Head') o.y = 1.98;
      if (name === 'L Foot') o.set(-0.15, 0.52, 0.10);
      if (name === 'R Foot') o.set(0.15, 0.18, -0.10);
      if (name === 'L Knee') o.set(-0.20, 0.92, -0.14);
      if (name === 'R Knee') o.set(0.20, 0.78, -0.10);
      if (name === 'L Hand') o.set(-0.55, 1.45, 0);
      if (name === 'R Hand') o.set(0.55, 1.45, 0);
    } else if (this.vehicle === 'cart') {
      // Seated in the cart: pelvis low, knees up, feet forward inside
      if (name === 'Pelvis') o.set(0, 0.55, 0.15);
      if (name === 'Chest') o.set(0, 0.98, 0.10);
      if (name === 'Head') o.set(0, 1.34, 0.08);
      if (name === 'L Shoulder') o.set(-0.24, 0.95, 0.10);
      if (name === 'R Shoulder') o.set(0.24, 0.95, 0.10);
      if (name === 'L Elbow') o.set(-0.38, 0.72, -0.05);
      if (name === 'R Elbow') o.set(0.38, 0.72, -0.05);
      if (name === 'L Hand') o.set(-0.30, 0.62, -0.35);
      if (name === 'R Hand') o.set(0.30, 0.62, -0.35);
      if (name === 'L Knee') o.set(-0.17, 0.62, -0.35);
      if (name === 'R Knee') o.set(0.17, 0.62, -0.35);
      if (name === 'L Foot') o.set(-0.17, 0.25, -0.55);
      if (name === 'R Foot') o.set(0.17, 0.25, -0.55);
    }
    return o;
  }

  /**
   * Set Iconic Hall of Meat mid-air pose
   */
  public setPose(pose: RagdollPose) {
    if (this.currentPose === pose) return;
    this.currentPose = pose;
    soundEngine.playPoseSwoosh();
  }

  /** Hall of Meat gesture: hand targets merged over the pose (see
   *  poseTargetMap). 'none' clears. Scoring lives in game/meatScoring.ts. */
  public setGesture(name: string) {
    if (this.currentGesture === name) return;
    this.currentGesture = name;
    if (name !== 'none') soundEngine.playPoseSwoosh();
  }

  /**
   * PUSH-OFF (Skate keep-falling): while bailed and touching (or just
   * above) the ground, shove the whole body up and along (dirX, dirZ) so
   * the fall — and the combo — keeps going. Torso gets the strongest
   * shove. Small cooldown so it cannot be spammed into flight.
   * Returns true when the push actually fired.
   */
  public pushOff(dirX: number, dirZ: number): boolean {
    if (!this.isBailed || this.getUpTimer >= 0 || this.pushOffCooldown > 0) return false;
    let nearGround = this.contactNow;
    if (!nearGround && this.lastTerrainFn) {
      nearGround = this.nodes.some(
        n => n.pos.y - this.lastTerrainFn!(n.pos.x, n.pos.z) < n.radius + 0.45,
      );
    }
    if (!nearGround) return false;

    let dx = dirX, dz = dirZ;
    const len = Math.hypot(dx, dz);
    if (len < 0.05) {
      // No direction given: push along current travel, else facing.
      const vx = this.characterVel.x, vz = this.characterVel.z;
      const vl = Math.hypot(vx, vz);
      if (vl > 0.5) { dx = vx / vl; dz = vz / vl; }
      else { dx = -Math.sin(this.characterHeading); dz = -Math.cos(this.characterHeading); }
    } else {
      dx /= len; dz /= len;
    }

    const PUSH = 4.6;  // horizontal shove (m/s)
    const LIFT = 5.6;  // upward shove (m/s)
    this.nodes.forEach((node, idx) => {
      const torso = idx === 1 || idx === 2;
      const scale = torso ? 1.35 : idx === 0 ? 1.15 : 1;
      node.vel.x += dx * PUSH * scale;
      node.vel.z += dz * PUSH * scale;
      node.vel.y = Math.max(node.vel.y, 0) + LIFT * scale;
      node.isGrounded = false;
    });
    this.contactNow = false;
    this.isSettled = false;
    this.settleTimer = 0;
    this.pushOffCooldown = 0.9;
    soundEngine.playPoseSwoosh();
    return true;
  }


  /**
   * Highest walkable surface at (x,z) whose top is at or below maxTopY:
   * terrain heightfield + tops of box colliders. This is what lets the
   * character STAND on the crane plank, stairs, ledges, benches, dumpster
   * and ramps instead of falling through everything that is not terrain.
   */
  public groundHeightAt(x: number, z: number, maxTopY: number,
                        terrainHeightFn: (x: number, z: number) => number,
                        colliders: Collider[]): number {
    let g = terrainHeightFn(x, z);
    if (g > maxTopY) g = -Infinity;
    for (const c of colliders) {
      if (c.isBroken || c.type === 'ramp') continue;
      const top = c.center.y + c.size.y / 2;
      if (top > maxTopY || top <= g) continue;
      if (Math.abs(x - c.center.x) <= c.size.x / 2 && Math.abs(z - c.center.z) <= c.size.z / 2) g = top;
    }
    return g;
  }

  /** Terrain normal from heightfield gradient (for slope contact). */
  private terrainNormal(x: number, z: number, fn: (x: number, z: number) => number): THREE.Vector3 {
    const e = 0.35;
    const dx = fn(x + e, z) - fn(x - e, z);
    const dz = fn(x, z + e) - fn(x, z - e);
    return new THREE.Vector3(-dx / (2 * e), 1, -dz / (2 * e)).normalize();
  }

  /**
   * Sphere-vs-world contact for one ragdoll node: heightfield + AABB
   * colliders, pushed out along the true contact normal (the old code
   * teleported every touching node to the TOP of the box, which is the
   * glitch/pop the boss saw). Returns impact normal speed (0 = no hit).
   */
  private collideNode(node: RagdollNode, terrainHeightFn: (x: number, z: number) => number,
                      colliders: Collider[]): number {
    let impact = 0;
    const r = node.radius;
    // Heightfield
    const gy = terrainHeightFn(node.pos.x, node.pos.z);
    if (node.pos.y - r < gy) {
      const n = this.terrainNormal(node.pos.x, node.pos.z, terrainHeightFn);
      const pen = gy - (node.pos.y - r);
      const push = pen / Math.max(0.35, n.y);
      node.pos.addScaledVector(n, push);
      node.collisionCorrection.addScaledVector(n, push);
      node.contactNormal.copy(n);
      const vn = node.vel.dot(n);
      if (vn < 0) impact = Math.max(impact, -vn);
      node.isGrounded = true;
    }
    // AABB colliders (sphere vs box, closest-point normal)
    for (const c of colliders) {
      if (c.isBroken || c.type === 'ramp') continue;
      const hx = c.size.x / 2, hy = c.size.y / 2, hz = c.size.z / 2;
      const dx = node.pos.x - c.center.x, dy = node.pos.y - c.center.y, dz = node.pos.z - c.center.z;
      if (Math.abs(dx) > hx + r || Math.abs(dy) > hy + r || Math.abs(dz) > hz + r) continue;
      const cx = THREE.MathUtils.clamp(dx, -hx, hx);
      const cy = THREE.MathUtils.clamp(dy, -hy, hy);
      const cz = THREE.MathUtils.clamp(dz, -hz, hz);
      const ox = dx - cx, oy = dy - cy, oz = dz - cz;
      const d2 = ox * ox + oy * oy + oz * oz;
      let n: THREE.Vector3; let pen: number;
      if (d2 > 0.000001) {
        const d = Math.sqrt(d2);
        if (d >= r) continue;
        n = new THREE.Vector3(ox / d, oy / d, oz / d);
        pen = r - d;
      } else {
        // Center inside the box: exit along the shallowest axis
        const px = hx - Math.abs(dx), py = hy - Math.abs(dy), pz = hz - Math.abs(dz);
        if (py <= px && py <= pz) { n = new THREE.Vector3(0, Math.sign(dy) || 1, 0); pen = py + r; }
        else if (px <= pz) { n = new THREE.Vector3(Math.sign(dx) || 1, 0, 0); pen = px + r; }
        else { n = new THREE.Vector3(0, 0, Math.sign(dz) || 1); pen = pz + r; }
      }
      node.pos.addScaledVector(n, pen);
      node.collisionCorrection.addScaledVector(n, pen);
      // Prefer an upward (ground) normal for the velocity response.
      if (n.y > node.contactNormal.y) node.contactNormal.copy(n);
      const vn = node.vel.dot(n);
      if (vn < 0) impact = Math.max(impact, -vn);
      if (n.y > 0.6) node.isGrounded = true;
      if (c.type === 'destructible' && c.onBreak && impact > 3.5) {
        c.onBreak();
        this.scoreMultiplier += 0.5;
        this.bailScore += 5000;
      }
    }
    return impact;
  }

  /**
   * Main Physics Step — fixed substeps (max 1/240 s) so a 75 m fall at
   * ~55 m/s moves ~0.23 m per step and cannot tunnel through floors,
   * stairs or ledges. Explicit velocities (the old Verlet prevPos scheme
   * changed speed whenever frame dt changed — a glitch source).
   */
  public update(
    dt: number,
    input: { x: number; y: number; jump: boolean; sprint: boolean; yaw?: number; trick?: string },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{
      type: 'box' | 'cylinder' | 'ramp' | 'destructible';
      center: THREE.Vector3;
      size: THREE.Vector3;
      onBreak?: () => void;
      isBroken?: boolean;
    }>
  ) {
    this.lastColliders = obstacleColliders as Collider[];
    this.lastTerrainFn = terrainHeightFn;
    const total = Math.min(dt, 0.05);
    if (total <= 0) { this.updateMeshTransforms(); return; }
    const steps = Math.max(1, Math.min(16, Math.ceil(total / (1 / 360))));
    const h = total / steps;
    for (let i = 0; i < steps; i++) {
      this.simTime += h;
      if (!this.isBailed) {
        this.updateStandingState(h, input, terrainHeightFn, obstacleColliders);
      } else {
        this.updateRagdollState(h, input, terrainHeightFn, obstacleColliders);
      }
    }
    this.stepWave3Gear(total, terrainHeightFn, obstacleColliders as Collider[]);
    this.updateMeshTransforms();
  }

  /** Wave 3 cloth/loose gear: verlet strip pinned at the pelvis, colliding
   *  with floor + collider triangles at radius+thickness clearance. */
  private stepWave3Gear(dt: number, terrainHeightFn: (x: number, z: number) => number,
                        colliders: Collider[]) {
    const pelvis = this.nodes[2]?.pos ?? this.characterPos;
    const anchor = { x: pelvis.x, y: pelvis.y + 0.05, z: pelvis.z };
    // Only nearby colliders become triangles (cloth never hits far geometry).
    const tris: any[] = [];
    for (const c of colliders) {
      if (c.isBroken || c.type === 'ramp') continue;
      if (Math.abs(c.center.x - pelvis.x) > c.size.x / 2 + 1.2) continue;
      if (Math.abs(c.center.z - pelvis.z) > c.size.z / 2 + 1.2) continue;
      if (Math.abs(c.center.y - pelvis.y) > c.size.y / 2 + 1.2) continue;
      tris.push(...boxTriangles(c.center, c.size));
      if (tris.length > 240) break;
    }
    const out = stepLooseGear(this.looseGear, Math.min(dt, 1 / 30), [anchor], {
      floorY: terrainHeightFn(pelvis.x, pelvis.z), triangles: tris,
      wind: { x: -this.characterVel.x * 2.2, y: 0, z: -this.characterVel.z * 2.2 },
    });
    this.gearContacts = out.contacts;
    if (!this.gearMesh) {
      const geom = new THREE.BufferGeometry();
      geom.setAttribute('position', new THREE.BufferAttribute(new Float32Array(7 * 3), 3));
      this.gearMesh = new THREE.Points(geom, new THREE.PointsMaterial({
        color: 0x27272a, size: 0.07, sizeAttenuation: true }));
      this.meshGroup.add(this.gearMesh);
    }
    const arr = (this.gearMesh.geometry.attributes.position as THREE.BufferAttribute).array as Float32Array;
    this.looseGear.particles.forEach((pt: any, i: number) => {
      arr[i * 3] = pt.pos.x; arr[i * 3 + 1] = pt.pos.y; arr[i * 3 + 2] = pt.pos.z;
    });
    this.gearMesh.geometry.attributes.position.needsUpdate = true;
  }

  /** Wave 3 theater: pose the body at a recorded frame (playback/scrub). */
  public applyReplayFrame(frame: { pos: {x:number;y:number;z:number};
      vel: {x:number;y:number;z:number}; heading: number; bailed: boolean }) {
    this.characterPos.set(frame.pos.x, frame.pos.y, frame.pos.z);
    this.characterVel.set(frame.vel.x, frame.vel.y, frame.vel.z);
    this.characterHeading = frame.heading;
    const rotMat = new THREE.Matrix4().makeRotationY(frame.heading);
    this.nodes.forEach(n => {
      const offset = this.getStandingNodeOffset(n.name).applyMatrix4(rotMat);
      n.pos.addVectors(this.characterPos, offset);
      n.prevPos.copy(n.pos); n.vel.copy(this.characterVel);
    });
    this.updateMeshTransforms();
  }

  private updateStandingState(
    dt: number,
    input: { x: number; y: number; jump: boolean; sprint: boolean; trick?: string },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{ type: string; center: THREE.Vector3; size: THREE.Vector3; onBreak?: () => void }>
  ) {
    const colliders = obstacleColliders as Collider[];
    const groundY = this.groundHeightAt(this.characterPos.x, this.characterPos.z,
      this.characterPos.y + 0.62, terrainHeightFn, colliders);

    // VAULT (parkour): a timed arc over a low obstacle — position is driven,
    // the character driver poses hands/legs from currentVault + vaultPhase.
    if (this.vaultTimer >= 0) {
      const DUR = 0.55;
      this.vaultTimer += dt;
      const t = Math.min(1, this.vaultTimer / DUR);
      this.vaultPhase = t;
      const arc = Math.sin(t * Math.PI) * this.vaultPeak;
      this.characterPos.lerpVectors(this.vaultFrom, this.vaultTo, t);
      this.characterPos.y = THREE.MathUtils.lerp(this.vaultFrom.y, this.vaultTo.y, t) + arc;
      if (t >= 1) {
        this.vaultTimer = -1;
        this.currentVault = null;
        this.vaultPhase = 0;
        this.characterVel.y = 0;
        this.isGrounded = true;
      }
      const rotMatV = new THREE.Matrix4().makeRotationY(this.characterHeading);
      this.nodes.forEach(n => {
        const offset = this.getStandingNodeOffset(n.name).applyMatrix4(rotMatV);
        n.pos.addVectors(this.characterPos, offset);
        n.prevPos.copy(n.pos);
        n.vel.copy(this.characterVel);
      });
      return;
    }

    // BIKES: dedicated two-wheel physics (pedal/brake, lean-steer, hop,
    // air pitch/roll + flips/grabs, landing-alignment crash -> bail).
    if (this.vehicle === 'bmx') {
      this.updateBikeState(dt, input, terrainHeightFn, obstacleColliders);
      return;
    }
    // Wave 2 modes: pogo spring bounce / unicycle balance (own physics).
    if (this.vehicle === 'pogo' || this.vehicle === 'unicycle') {
      this.updateWave2VehicleState(dt, input, terrainHeightFn, obstacleColliders);
      return;
    }

    const speedMult = (MODE_TUNING as any)[this.vehicle]?.speedMult ?? 1.0; // Wave 3 tuning table
    const baseSpeed = (input.sprint ? 14 : 8) * speedMult;

    // Heading rotation from left/right input.
    // SKATEBOARD uses the Waxline (MIT) carve model: curvature limit
    // min(1.0, 7.0 / v^2) — the faster you go, the wider the carve.
    if (Math.abs(input.x) > 0.05) {
      if (this.vehicle === 'skateboard') {
        const v = Math.hypot(this.characterVel.x, this.characterVel.z);
        const curvature = Math.min(1.0, 7.0 / Math.max(1, v * v));
        this.characterHeading -= input.x * curvature * Math.max(0.6, v) * dt;
      } else {
        this.characterHeading -= input.x * 2.8 * dt;
      }
    }

    // Forward/backward drive
    const forward = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));

    if (this.vehicle === 'skateboard' && this.isGrounded) {
      // Waxline (MIT) push-stroke model, from its CLEANROOM numbers:
      // each stroke adds dv = 1.75 * (1 - v/7.5)^0.6, at most one plant
      // every ~0.45 s; push top speed 7.5 m/s, pump/sprint top 8.5 m/s.
      const v = Math.hypot(this.characterVel.x, this.characterVel.z);
      // Wave 2 Skate-style controls: push strokes, hold-to-charge ollie,
      // kick tricks (J/K/L), combo banked on landing. Events drive physics.
      const landedNow = this.wasAirborneSkate && this.isGrounded;
      this.wasAirborneSkate = !this.isGrounded;
      const skateEvents: any[] = stepSkate(this.wave2Skate, dt, {
        push: input.y > 0.05, chargeHeld: input.jump, grounded: this.isGrounded,
        speed: v, kick: input.trick, landed: landedNow,
      });
      for (const ev of skateEvents) {
        if (ev.type === 'push' && v < 8.5) {
          this.characterVel.x += forward.x * ev.dv * Math.max(0.2, input.y);
          this.characterVel.z += forward.z * ev.dv * Math.max(0.2, input.y);
          soundEngine.playWave2Event('pushTick', 'skateboard');
        } else if (ev.type === 'pop') {
          this.characterVel.y = ev.vy;
          this.isGrounded = false;
          soundEngine.playWave2Event('pop', 'skateboard'); // deck pop, never motor
        } else if (ev.type === 'trick') {
          this.wave2Trick = ev.name;
          this.bailScore += ev.points;
        } else if (ev.type === 'land') {
          this.bailScore += ev.banked;
          soundEngine.playImpactThud(0.3);
        }
      }
      if (this.wave2Skate.trick) this.wave2Trick = this.wave2Skate.trick;
      if (input.sprint) {
        const target = 8.5;
        if (v < target && input.y > 0.05) {
          this.characterVel.x += forward.x * 3.2 * dt * input.y;
          this.characterVel.z += forward.z * 3.2 * dt * input.y;
        }
      }
      // Rolling resistance + no reverse drive on a board
      const drag = Math.max(0, 1 - 0.25 * dt);
      this.characterVel.x *= drag;
      this.characterVel.z *= drag;
      if (input.y < -0.05) { // brake
        this.characterVel.x *= Math.max(0, 1 - 3 * dt);
        this.characterVel.z *= Math.max(0, 1 - 3 * dt);
      }
    } else {
      const targetVelX = forward.x * input.y * baseSpeed;
      const targetVelZ = forward.z * input.y * baseSpeed;

      // Smooth acceleration
      const accel = this.isGrounded ? 12 : 3;
      this.characterVel.x += (targetVelX - this.characterVel.x) * accel * dt;
      this.characterVel.z += (targetVelZ - this.characterVel.z) * accel * dt;
    }

    // Wave 2 air tricks on the board (kickflip/heelflip/shove-it mid-air)
    if (this.vehicle === 'skateboard' && !this.isGrounded && input.trick) {
      const evs: any[] = stepSkate(this.wave2Skate, dt, { grounded: false, kick: input.trick });
      for (const ev of evs) if (ev.type === 'trick') { this.wave2Trick = ev.name; this.bailScore += ev.points; }
    }
    // Wave 2 parkour wall-kick: airborne jump near a wall kicks off it.
    if (this.vehicle === 'foot' && !this.isGrounded && input.jump && !this.prevJumpHeld
        && this.currentAirTime > 0.15) {
      const ahead = this.characterPos.clone().addScaledVector(forward, 1.0);
      let wallDist = Infinity;
      for (const obs of obstacleColliders) {
        const top = obs.center.y + obs.size.y / 2;
        if (top - this.characterPos.y <= 0.62) continue;
        if (Math.abs(ahead.x - obs.center.x) < obs.size.x / 2 + 0.35
            && Math.abs(ahead.z - obs.center.z) < obs.size.z / 2 + 0.35) wallDist = 0.8;
      }
      const kick: any = (parkourWallKick as any)({ airborne: true, jumpPressed: true, wallDist, heading: this.characterHeading });
      if (kick) {
        this.characterVel.x = kick.impulse.x; this.characterVel.z = kick.impulse.z;
        this.characterVel.y = kick.impulse.y;
        this.wave2Trick = kick.name; this.bailScore += kick.points;
        soundEngine.playWave2Event('pushTick', 'foot');
      }
    }
    this.prevJumpHeld = input.jump;

    // Gravity
    this.characterVel.y -= 25 * dt;

    // Vault trigger: jump pressed while running at a low obstacle
    if (input.jump && this.isGrounded && this.vehicle === 'foot') {
      const ahead = this.characterPos.clone().addScaledVector(forward, 1.15);
      for (const obs of obstacleColliders) {
        const top = obs.center.y + obs.size.y / 2;
        const base = obs.center.y - obs.size.y / 2;
        const withinX = Math.abs(ahead.x - obs.center.x) < obs.size.x / 2 + 0.35;
        const withinZ = Math.abs(ahead.z - obs.center.z) < obs.size.z / 2 + 0.35;
        if (withinX && withinZ && top - groundY >= 0.45 && top - groundY <= 1.35 && base <= groundY + 0.4) {
          const depth = Math.max(obs.size.x, obs.size.z);
          this.vaultFrom.copy(this.characterPos);
          this.vaultTo.copy(this.characterPos).addScaledVector(forward, depth + 1.6);
          this.vaultTo.y = Math.max(0, this.groundHeightAt(this.vaultTo.x, this.vaultTo.z, top + 0.55, terrainHeightFn, colliders));
          this.vaultPeak = (top - groundY) + 0.55;
          const kinds: VaultType[] = ['kong', 'dash', 'lazy'];
          this.currentVault = input.sprint ? 'dash' : kinds[this.vaultCycle++ % kinds.length];
          this.vaultTimer = 0;
          this.vaultPhase = 0;
          soundEngine.playJump('foot');
          return;
        }
      }
    }

    // Jump / Ollie — skateboard pop uses the Waxline ollie apex (~0.85 m at
    // grade 5): v = sqrt(2 * g * h) with this game's g = 25 -> ~6.5.
    if (input.jump && this.isGrounded && this.vehicle !== 'skateboard') {
      const jumpPower = (MODE_TUNING as any)[this.vehicle]?.jumpPower || 9.5; // Wave 3 tuning; skate pop = Wave 2
      this.characterVel.y = jumpPower;
      this.isGrounded = false;
      soundEngine.playJump(this.vehicle);
    }

    // Apply movement with wall blocking: a surface rising more than a
    // step (0.55 m) in front is a WALL, not ground — slide along it
    // instead of teleporting up or clipping through.
    const prevPos = this.characterPos.clone();
    const prevGround = groundY === -Infinity ? prevPos.y : groundY;
    this.characterPos.addScaledVector(this.characterVel, dt);
    const newGround = this.groundHeightAt(this.characterPos.x, this.characterPos.z,
      prevPos.y + 0.62, terrainHeightFn, colliders);
    if (newGround !== -Infinity && newGround > prevGround + 0.62 && this.characterVel.y <= 0.5
        && prevPos.y < newGround - 0.05) {
      // Blocked: try axis-separated slides
      const tryX = new THREE.Vector3(this.characterPos.x, prevPos.y, prevPos.z);
      const tryZ = new THREE.Vector3(prevPos.x, prevPos.y, this.characterPos.z);
      const gX = this.groundHeightAt(tryX.x, tryX.z, prevPos.y + 0.62, terrainHeightFn, colliders);
      const gZ = this.groundHeightAt(tryZ.x, tryZ.z, prevPos.y + 0.62, terrainHeightFn, colliders);
      if (gX !== -Infinity && gX <= prevGround + 0.62) { this.characterPos.x = tryX.x; this.characterPos.z = prevPos.z; this.characterVel.z = 0; }
      else if (gZ !== -Infinity && gZ <= prevGround + 0.62) { this.characterPos.z = tryZ.z; this.characterPos.x = prevPos.x; this.characterVel.x = 0; }
      else { this.characterPos.x = prevPos.x; this.characterPos.z = prevPos.z; }
    }

    // Ground contact (sampled AFTER moving, at the new x/z — the old code
    // sampled before moving, so fast falls tunneled and landed late)
    const gNow = this.groundHeightAt(this.characterPos.x, this.characterPos.z,
      Math.max(prevPos.y, this.characterPos.y) + 0.62, terrainHeightFn, colliders);
    const floorY = gNow === -Infinity ? terrainHeightFn(this.characterPos.x, this.characterPos.z) : gNow;
    if (this.characterPos.y <= floorY) {
      const fallSpeed = -this.characterVel.y;
      this.characterPos.y = floorY;
      // Wave 2 parkour bail law on foot: roll save window or eat it.
      if (this.vehicle === 'foot' && fallSpeed > 8.5) {
        const verdict = evaluateParkourLanding({
          fallSpeed, speed: Math.hypot(this.characterVel.x, this.characterVel.z),
          roll: input.sprint, sprint: input.sprint,
        });
        if (verdict.action === 'bail') {
          this.triggerBail(new THREE.Vector3(0, 2.5, 0));
          this.lastBailType = 'parkour_bail';
          return;
        }
        if (verdict.action === 'roll') {
          this.wave2Trick = 'Breakfall Roll';
          this.characterVel.x += forward.x * 3.5;
          this.characterVel.z += forward.z * 3.5;
          soundEngine.playImpactThud(0.45);
        }
      }
      if (fallSpeed > 16) { this.triggerBail(); return; }
      // Slope: kill velocity into the slope, keep tangential (ride ramps)
      const n = this.terrainNormal(this.characterPos.x, this.characterPos.z, terrainHeightFn);
      if (n.y < 0.98 && this.vehicle !== 'foot') {
        const vn = this.characterVel.dot(n);
        if (vn < 0) this.characterVel.addScaledVector(n, -vn);
      } else if (this.characterVel.y < 0) {
        this.characterVel.y = 0;
      }
      this.isGrounded = true;
      this.currentAirTime = 0;
    } else if (this.isGrounded && this.characterVel.y <= 0 && this.characterPos.y - floorY < 0.45) {
      // Ground snap: stay glued rolling down slopes/stairs instead of
      // launching off every lip at speed
      this.characterPos.y = floorY;
      this.characterVel.y = Math.min(this.characterVel.y, 0);
      this.isGrounded = true;
    } else {
      this.isGrounded = false;
      this.currentAirTime += dt;
    }

    // Solid-obstacle crash: capsule (pos..pos+1.4) vs AABB. Steppable tops
    // are ground (handled above); a tall solid hit at speed = crash bail,
    // head-on in the car = windshield ejection. Slow contact just stops.
    for (const obs of colliders) {
      if (obs.isBroken || obs.type === 'ramp') continue;
      const top = obs.center.y + obs.size.y / 2;
      const bottom = obs.center.y - obs.size.y / 2;
      if (top - this.characterPos.y <= 0.62) continue;
      const within = Math.abs(this.characterPos.x - obs.center.x) < obs.size.x / 2 + 0.32
        && Math.abs(this.characterPos.z - obs.center.z) < obs.size.z / 2 + 0.32
        && this.characterPos.y < top && this.characterPos.y + 1.4 > bottom;
      if (!within) continue;
      const speed = Math.hypot(this.characterVel.x, this.characterVel.z);
      if (speed > 4) {
        if (obs.onBreak) obs.onBreak();
        if (this.vehicle === 'cart' && speed > 11) {
          const fwd = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));
          this.triggerBail(fwd.multiplyScalar(speed * 0.9).add(new THREE.Vector3(0, 7.5, 0)));
          this.lastBailType = 'windshield';
          this.slowMoBursts++;
        } else {
          this.triggerBail(new THREE.Vector3(0, 5, 0));
          this.lastBailType = 'auto';
        }
        return;
      }
      // Slow: push out horizontally along the shallow axis
      const px = obs.size.x / 2 + 0.32 - Math.abs(this.characterPos.x - obs.center.x);
      const pz = obs.size.z / 2 + 0.32 - Math.abs(this.characterPos.z - obs.center.z);
      if (px < pz) { this.characterPos.x += Math.sign(this.characterPos.x - obs.center.x || 1) * px; this.characterVel.x = 0; }
      else { this.characterPos.z += Math.sign(this.characterPos.z - obs.center.z || 1) * pz; this.characterVel.z = 0; }
    }

    // Sync ragdoll nodes to the standing pose (vehicle-aware offsets)
    const rotMat = new THREE.Matrix4().makeRotationY(this.characterHeading);
    this.nodes.forEach(n => {
      const offset = this.getStandingNodeOffset(n.name).applyMatrix4(rotMat);
      n.pos.addVectors(this.characterPos, offset);
      n.prevPos.copy(n.pos);
      n.vel.copy(this.characterVel);
    });
  }

  /** Wave 2 pogo/unicycle riding state — delegates to wave2 steppers. */
  private updateWave2VehicleState(
    dt: number,
    input: { x: number; y: number; jump: boolean; sprint: boolean; trick?: string },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{ type: string; center: THREE.Vector3; size: THREE.Vector3; onBreak?: () => void }>
  ) {
    const colliders = obstacleColliders as Collider[];
    const groundAt = (x: number, z: number) => {
      const g = this.groundHeightAt(x, z, this.characterPos.y + 0.62, terrainHeightFn, colliders);
      return g === -Infinity ? terrainHeightFn(x, z) : g;
    };
    const st = this.vehicle === 'pogo' ? this.pogo : this.unicycle;
    // Resync if teleported (respawn/spot change) instead of simulating across the map.
    if (Math.hypot(st.pos.x - this.characterPos.x, st.pos.z - this.characterPos.z) > 6) {
      st.pos = { x: this.characterPos.x, y: this.characterPos.y, z: this.characterPos.z };
      st.heading = this.characterHeading;
    }
    const groundY = groundAt(st.pos.x, st.pos.z);
    const events = this.vehicle === 'pogo'
      ? stepPogo(st, dt, { steer: input.x, forward: input.y, chargeHeld: input.jump }, { groundY })
      : stepUnicycle(st, dt, { steer: input.x, forward: input.y, jump: input.jump }, { groundY });
    this.characterPos.set(st.pos.x, Math.max(st.pos.y, groundAt(st.pos.x, st.pos.z)), st.pos.z);
    this.characterVel.set(st.vel.x, st.vel.y, st.vel.z);
    this.characterHeading = st.heading;
    this.isGrounded = st.grounded;
    this.currentAirTime = st.grounded ? 0 : this.currentAirTime + dt;
    this.wave2Trick = this.vehicle === 'pogo'
      ? (st.grounded ? 'Spring Loaded' : 'Pogo Air')
      : (Math.abs(st.balance) > 0.55 ? 'Wobbling!' : 'Balanced');
    for (const ev of events) {
      if (ev.type === 'springBoing') soundEngine.playWave2Event('springBoing', 'pogo');
      else if (ev.type === 'hop') soundEngine.playWave2Event('chainClick', 'unicycle');
      else if (ev.type === 'land') soundEngine.playImpactThud(0.3);
      else if (ev.type === 'bail') {
        this.triggerBail(new THREE.Vector3(st.vel.x * 0.4, 4.5, st.vel.z * 0.4));
        this.lastBailType = this.vehicle === 'pogo' ? 'pogo_bail' : 'unicycle_bail';
        return;
      }
    }
    // Solid-obstacle crash at speed ejects the rider (same law as bike).
    const speed = Math.hypot(st.vel.x, st.vel.z);
    for (const obs of colliders) {
      if (obs.isBroken || obs.type === 'ramp') continue;
      const top = obs.center.y + obs.size.y / 2;
      if (top - this.characterPos.y <= 0.62) continue;
      const within = Math.abs(this.characterPos.x - obs.center.x) < obs.size.x / 2 + 0.3
        && Math.abs(this.characterPos.z - obs.center.z) < obs.size.z / 2 + 0.3
        && this.characterPos.y < top && this.characterPos.y + 1.2 > obs.center.y - obs.size.y / 2;
      if (within && speed > 4.5) {
        if (obs.onBreak) obs.onBreak();
        const fwd = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));
        this.triggerBail(fwd.multiplyScalar(speed * 0.6).add(new THREE.Vector3(0, 5.5, 0)));
        this.lastBailType = this.vehicle === 'pogo' ? 'pogo_bail' : 'unicycle_bail';
        return;
      }
    }
    // Wave 3 bespoke animation: pogo feet-on-pegs/hands-on-bar crouch-stretch,
    // unicycle feet glued to exact pedal contact + balance windmill arms.
    const pose: any = this.vehicle === 'pogo'
      ? pogoAnimPose(st, this.simTime) : unicycleAnimPose(st, this.simTime);
    const targets: { [name: string]: any } = {
      'Head': pose.head, 'Chest': pose.chest, 'Pelvis': pose.pelvis,
      'L Hand': pose.handL, 'R Hand': pose.handR,
      'L Knee': pose.kneeL, 'R Knee': pose.kneeR,
      'L Foot': pose.footL, 'R Foot': pose.footR,
      'L Shoulder': { x: -0.24, y: pose.chest.y + 0.06, z: pose.chest.z },
      'R Shoulder': { x: 0.24, y: pose.chest.y + 0.06, z: pose.chest.z },
      'L Elbow': { x: -0.34, y: (pose.chest.y + pose.handL.y) / 2, z: pose.handL.z * 0.5 },
      'R Elbow': { x: 0.34, y: (pose.chest.y + pose.handR.y) / 2, z: pose.handR.z * 0.5 },
    };
    const rotMat = new THREE.Matrix4().makeRotationY(this.characterHeading);
    this.nodes.forEach(n => {
      const t = targets[n.name];
      const offset = (t ? new THREE.Vector3(t.x, t.y, t.z)
        : this.getStandingNodeOffset(n.name)).applyMatrix4(rotMat);
      n.pos.addVectors(this.characterPos, offset);
      n.prevPos.copy(n.pos);
      n.vel.copy(this.characterVel);
    });
  }

  /** BIKES standing/riding state — delegates to BikeController. */
  private updateBikeState(
    dt: number,
    input: { x: number; y: number; jump: boolean; sprint: boolean; trick?: string },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{ type: string; center: THREE.Vector3; size: THREE.Vector3; onBreak?: () => void }>
  ) {
    const headingRef = { value: this.characterHeading };
    const bikeGround = (x: number, z: number) => {
      const g = this.groundHeightAt(x, z, this.characterPos.y + 0.55, terrainHeightFn, obstacleColliders as Collider[]);
      return g === -Infinity ? terrainHeightFn(x, z) : g;
    };
    const events = this.bike.update(dt, input, this.characterPos, this.characterVel, headingRef, bikeGround);
    this.characterHeading = headingRef.value;
    this.isGrounded = this.bike.grounded;
    this.currentAirTime = this.bike.airTime;

    for (const ev of events) {
      if (ev.type === 'hop') soundEngine.playJump('bmx');
      else if (ev.type === 'land') { if (ev.impact > 6) soundEngine.playImpactThud(0.35); }
      else if (ev.type === 'crash') {
        this.triggerBail(ev.impulse);
        this.lastBailType = 'bike_bail';
        return;
      }
    }

    // Obstacle crash while riding: real AABB overlap with a solid whose
    // top is above step-up height, at speed, ejects the rider.
    for (const obs of obstacleColliders as Collider[]) {
      if (obs.isBroken || obs.type === 'ramp') continue;
      const top = obs.center.y + obs.size.y / 2;
      if (top - this.characterPos.y <= 0.62) continue; // rideable surface
      const within = Math.abs(this.characterPos.x - obs.center.x) < obs.size.x / 2 + 0.3
        && Math.abs(this.characterPos.z - obs.center.z) < obs.size.z / 2 + 0.3
        && this.characterPos.y < top && this.characterPos.y + 1.2 > obs.center.y - obs.size.y / 2;
      if (within && Math.abs(this.bike.speed) > 4.5) {
        if (obs.onBreak) obs.onBreak();
        const fwd = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));
        this.triggerBail(fwd.multiplyScalar(this.bike.speed * 0.6).add(new THREE.Vector3(0, 5.5, 0)));
        this.lastBailType = 'bike_bail';
        return;
      }
    }

    // Sync ragdoll nodes to the riding pose (hands on grips, feet on
    // pedals, pelvis on/above the seat) so the dummy fallback, bail
    // origin and character driver all agree.
    const f = this.bike.frame(this.characterPos, this.characterHeading);
    const stand = this.bike.standing;
    const pelvis = f.seat.clone().lerp(f.bb.clone().add(new THREE.Vector3(0, 0.62, 0.02)), stand);
    pelvis.y += 0.10;
    const chest = pelvis.clone().add(new THREE.Vector3(
      -Math.sin(this.characterHeading) * 0.22, 0.42, -Math.cos(this.characterHeading) * 0.22));
    const head = chest.clone().add(new THREE.Vector3(
      -Math.sin(this.characterHeading) * 0.08, 0.34, -Math.cos(this.characterHeading) * 0.08));
    const targets: { [name: string]: THREE.Vector3 } = {
      'Head': head, 'Chest': chest, 'Pelvis': pelvis,
      'L Shoulder': chest.clone().add(new THREE.Vector3(-0.2, 0.02, 0)),
      'R Shoulder': chest.clone().add(new THREE.Vector3(0.2, 0.02, 0)),
      'L Hand': f.gripL, 'R Hand': f.gripR,
      'L Elbow': chest.clone().lerp(f.gripL, 0.5).add(new THREE.Vector3(-0.06, -0.08, 0)),
      'R Elbow': chest.clone().lerp(f.gripR, 0.5).add(new THREE.Vector3(0.06, -0.08, 0)),
      'L Knee': pelvis.clone().lerp(f.pedalL, 0.55).add(new THREE.Vector3(0, 0.06, 0)),
      'R Knee': pelvis.clone().lerp(f.pedalR, 0.55).add(new THREE.Vector3(0, 0.06, 0)),
      'L Foot': f.pedalL, 'R Foot': f.pedalR,
    };
    if (this.bike.grab === 'one_hand') targets['R Hand'] = head.clone().add(new THREE.Vector3(0.35, 0.25, 0));
    if (this.bike.grab === 'seat_grab') targets['R Hand'] = f.seat.clone().add(new THREE.Vector3(0.08, 0.05, 0));
    if (this.bike.grab === 'tire_grab') targets['R Hand'] = f.rearTire.clone().add(new THREE.Vector3(0.1, 0.12, 0));
    this.nodes.forEach(n => {
      const t = targets[n.name];
      if (t) { n.pos.copy(t); n.prevPos.copy(t); n.vel.copy(this.characterVel); }
    });
  }

  /** Air flip while riding (rider stays on; landing alignment decides). */
  public startBikeFlip(kind: FlipType) {
    if (this.vehicle !== 'bmx' || this.isBailed) return;
    this.bike.startFlip(kind);
    soundEngine.playPoseSwoosh();
  }

  public setBikeGrab(grab: BikeGrabType) {
    if (this.vehicle !== 'bmx' || this.isBailed || this.bike.grounded) return;
    this.bike.grab = grab;
    if (grab !== 'none') soundEngine.playPoseSwoosh();
  }

  private updateRagdollState(
    dt: number,
    input: { x: number; y: number; yaw?: number },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{
      type: 'box' | 'cylinder' | 'ramp' | 'destructible';
      center: THREE.Vector3;
      size: THREE.Vector3;
      onBreak?: () => void;
      isBroken?: boolean;
    }>
  ) {
    this.bailTimer += dt;
    this.currentAirTime += dt;
    if (this.pushOffCooldown > 0) this.pushOffCooldown -= dt;
    if (this.currentPose !== 'none') this.poseHeldTime += dt; else this.poseHeldTime = 0;

    // FLIPS: rotate the whole body around the pelvis on the flip axis.
    if (this.flipRemaining > 0 && this.flipAxis) {
      const step = Math.sign(this.flipSpeed) * Math.min(Math.abs(this.flipSpeed) * dt, this.flipRemaining);
      const center = this.nodes[2].pos;
      this.nodes.forEach(n => {
        n.pos.sub(center).applyAxisAngle(this.flipAxis!, step).add(center);
        n.vel.applyAxisAngle(this.flipAxis!, step);
      });
      this.flipRemaining -= Math.abs(step);
    }

    // MID-AIR BODY STEERING (Hall of Meat body control): stick pitches and
    // rolls the falling body, yaw input twists it — small, constant authority.
    if (Math.abs(input.y) > 0.05 || Math.abs(input.x) > 0.05 || Math.abs(input.yaw ?? 0) > 0.05) {
      const center = this.nodes[2].pos;
      const fwd = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));
      const right = new THREE.Vector3(-fwd.z, 0, fwd.x);
      const pitch = input.y * 1.6 * dt;
      const roll = -input.x * 1.6 * dt;
      const yawA = (input.yaw ?? 0) * 1.8 * dt;
      this.nodes.forEach(n => {
        if (Math.abs(pitch) > 0.0001) { n.pos.sub(center).applyAxisAngle(right, pitch).add(center); n.vel.applyAxisAngle(right, pitch); }
        if (Math.abs(roll) > 0.0001) { n.pos.sub(center).applyAxisAngle(fwd, roll).add(center); n.vel.applyAxisAngle(fwd, roll); }
        if (Math.abs(yawA) > 0.0001) { n.pos.sub(center).applyAxisAngle(new THREE.Vector3(0, 1, 0), yawA).add(center); n.vel.applyAxisAngle(new THREE.Vector3(0, 1, 0), yawA); }
      });
    }

    // Wave 2 flail/hit-reaction/gravity: terminal-softened gravity,
    // speed-driven limb windmill damped by muscle tension, hit reactions.
    this.euphoriaBehavior = selectEuphoriaBehavior({
      airborne: !this.contactNow, contact: this.contactNow,
      speed: this.nodes[1].vel.length(),
      broken: this.bones.filter(b => b.isBroken).length,
    });
    const flailOut = stepFlail(this.wave2Flail, dt, {
      bailed: true, vy: this.nodes[1].vel.y,
      speed: this.nodes[1].vel.length(),
      muscle: Math.max(this.muscleTension, BEHAVIOR_TENSION[this.euphoriaBehavior] ?? 0),
    });
    // Gravity & Air Steering Forces
    const gravity = new THREE.Vector3(0, flailOut.gravity, 0);
    const steerForce = new THREE.Vector3(-input.x * 12, 0, -input.y * 12);

    // Track rotations around torso
    const chestPos = this.nodes[1].pos;
    const pelvisPos = this.nodes[2].pos;
    const currentAngle = Math.atan2(chestPos.y - pelvisPos.y, chestPos.z - pelvisPos.z);
    this.rotationsCount += Math.abs(currentAngle - this.prevTorsoAngle) / (Math.PI * 2);
    this.prevTorsoAngle = currentAngle;

    // GET-UP DRIVE: while getting up, muscles drive the body through the
    // get-up motion (lying -> hands/knees -> standing) instead of physics.
    if (this.getUpTimer >= 0) {
      this.contactNow = true; // hands/knees/feet are on the ground getting up
      this.driveGetUp(dt);
      this.characterPos.copy(this.nodes[1].pos);
      this.characterVel.set(0, 0, 0);
      return;
    }

    // Pose muscle targets (torso frame) — muscles PULL limbs toward the
    // pose; bone lengths never change. (Old code scaled rest lengths
    // x0.65/x1.15 per pose: limbs literally shrank and grew.)
    const poseTargets = this.poseTargetMap();

    // 1. Integrate (explicit velocity, substepped by update())
    this.nodes.forEach((node, idx) => {
      node.acc.copy(gravity);
      node.acc.add(steerForce);
      node.isGrounded = false;
      node.collisionCorrection.set(0, 0, 0);
      node.contactNormal.set(0, 0, 0);

      // Pose muscles: spring toward the pose target, strength scales with
      // the limp<->stiff slider and the bone's remaining health.
      const pt = poseTargets.get(idx);
      if (pt) {
        const k = 260 * (0.15 + 0.85 * this.muscleTension) * this.muscleStrength(node.boneId);
        node.acc.addScaledVector(pt.clone().sub(node.pos), k);
        // Muscle damping: k=260 springs with only 1.8 damping were badly
        // underdamped and pumped energy through the constraints/contact,
        // keeping a landed body sliding. 7.0 settles the pose instead.
        node.acc.addScaledVector(node.vel, -7.0 * this.muscleTension);
        // Direct muscle steering toward the target (pose authority):
        // muscles move the limb, they don't just tug it.
        node.vel.addScaledVector(pt.clone().sub(node.pos),
          dt * 3 * (0.2 + 0.8 * this.muscleTension) * this.muscleStrength(node.boneId));
      }

      // MUSCLES (active-ragdoll pattern): the body protects itself.
      if (idx === 0) {
        const chest = this.nodes[1].pos;
        const pelvis = this.nodes[2].pos;
        const axis = chest.clone().sub(pelvis).normalize();
        const target = chest.clone().addScaledVector(axis, 0.40);
        node.acc.addScaledVector(target.sub(node.pos),
          42 * this.muscleStrength('cervical') * (0.25 + 0.75 * this.muscleTension));
      }
      if (idx === 4 || idx === 6) {
        const heightAboveGround = node.pos.y - terrainHeightFn(node.pos.x, node.pos.z);
        if (node.vel.y < -2 && heightAboveGround < 2.4 && this.currentPose === 'none' && this.currentGesture === 'none') {
          node.acc.y -= 20 * this.muscleStrength(node.boneId) * (0.25 + 0.75 * this.muscleTension);
        }
      }

      const fl = flailOut.limbAccel[idx];
      if (fl) node.acc.add(new THREE.Vector3(fl.x, fl.y, fl.z));
      node.vel.addScaledVector(node.acc, dt);
      node.vel.multiplyScalar(Math.max(0, 1 - flailOut.drag * dt)); // Wave 2 air drag
      node.prevPos.copy(node.pos);
      node.pos.addScaledVector(node.vel, dt);
      node.acc.set(0, 0, 0);
    });

    // 2. Solve: rigid bone lengths + joint-limit ranges + collisions,
    // iterated together so contact and skeleton agree (no jitter, no
    // sinking, no stretch). PBD velocity update at the end.
    const colliders = obstacleColliders as Collider[];
    const impacts = new Map<number, number>();
    for (let iter = 0; iter < 8; iter++) {
      this.constraints.forEach(c => {
        const nodeA = this.nodes[c.nodeA];
        const nodeB = this.nodes[c.nodeB];
        const delta = nodeB.pos.clone().sub(nodeA.pos);
        const dist = delta.length();
        if (dist < 0.000001) return;
        let target = c.restLength;
        if (c.minLength !== undefined && c.maxLength !== undefined) {
          if (dist >= c.minLength && dist <= c.maxLength) return; // inside joint limit
          target = THREE.MathUtils.clamp(dist, c.minLength, c.maxLength);
        }
        const diff = (dist - target) / dist;
        const totalMass = nodeA.mass + nodeB.mass;
        // Bone links are rigid regardless of muscle tone; broken bones
        // soften only the soft stabilizers, never the bone length itself.
        const soft = c.stiffness < 0.9
          ? (0.45 + 0.55 * Math.min(this.muscleStrength(nodeA.boneId), this.muscleStrength(nodeB.boneId)))
            * (0.4 + 0.6 * this.muscleTension)
          : 1;
        const wA = (nodeB.mass / totalMass) * c.stiffness * soft;
        const wB = (nodeA.mass / totalMass) * c.stiffness * soft;
        nodeA.pos.addScaledVector(delta, diff * wA);
        nodeB.pos.addScaledVector(delta, -diff * wB);
      });
      this.nodes.forEach((node, idx) => {
        const imp = this.collideNode(node, terrainHeightFn, colliders);
        if (imp > 0) impacts.set(idx, Math.max(impacts.get(idx) ?? 0, imp));
      });
    }
    // PBD velocity update: velocity follows the solved positions, which is
    // what makes resting contact stable instead of jittery. Collision
    // push-out is EXCLUDED: a node found deep inside a deck/quarter box
    // gets pushed out by metres in one 1/360 s substep, and dividing that
    // teleport by dt launched the body at 10,137 km/h (proven on screen
    // 2026-12-14). Contact bounce/friction is applied to the velocity
    // here instead (the old code applied it inside collideNode, where
    // this update immediately overwrote it).
    const MAX_NODE_SPEED = 60; // m/s backstop (~216 km/h; a 75 m fall peaks ~55)
    this.nodes.forEach(node => {
      node.vel.copy(node.pos).sub(node.prevPos).sub(node.collisionCorrection).divideScalar(dt);
      if (node.contactNormal.lengthSq() > 0) {
        const n = node.contactNormal;
        const vn = node.vel.dot(n);
        if (vn < 0) {
          const rest = -vn > 6 ? 0.18 : 0; // small bounce on hard hits only
          node.vel.addScaledVector(n, -(1 + rest) * vn);
        }
        // Contact friction: tangential velocity bleeds at ~7/s, so a
        // landed body slides to a stop instead of skating at 35 km/h.
        const vt = node.vel.clone().addScaledVector(n, -node.vel.dot(n));
        node.vel.addScaledVector(vt, -(1 - Math.exp(-7 * dt)));
      }
      const sp = node.vel.length();
      if (sp > MAX_NODE_SPEED) node.vel.multiplyScalar(MAX_NODE_SPEED / sp);
      // Resting contact sleep: grounded slow nodes bleed velocity so the
      // body settles dead instead of jittering on the floor.
      if (node.isGrounded && node.vel.lengthSq() < 6.25) {
        node.vel.multiplyScalar(Math.exp(-7 * dt));
        if (node.vel.lengthSq() < 0.0025) node.vel.set(0, 0, 0);
      }
    });
    // Bone impacts: once per node per 0.25 s, from true normal speed
    impacts.forEach((speed, idx) => {
      if (speed < 7.5) return;
      const last = this.impactCooldown.get(idx) ?? -1;
      if (this.simTime - last < 0.25) return;
      this.impactCooldown.set(idx, this.simTime);
      this.handleBoneImpact(this.nodes[idx], speed);
    });

    // LEDGE HOLD: a grabbed hand stays pinned to its anchor while the body
    // hangs from it, until the hold timer runs out or the player releases.
    if (this.ledgeHold) {
      this.ledgeHold.timeLeft -= dt;
      const hn = this.nodes[this.ledgeHold.node];
      hn.pos.copy(this.ledgeHold.anchor);
      hn.prevPos.copy(this.ledgeHold.anchor);
      hn.vel.set(0, 0, 0);
      if (this.ledgeHold.timeLeft <= 0) this.ledgeHold = null;
    }

    // Update center position for camera tracking
    this.characterPos.copy(this.nodes[1].pos);
    const avgVel = this.nodes[1].vel.clone();
    this.characterVel.copy(avgVel);

    // Update flight distance & stats
    this.totalFlightDist = this.bailStartPos.distanceTo(this.characterPos);
    // dt-scaled: this runs per physics substep (~360/s), so the unscaled
    // form farmed score ~6x faster than the 60 fps rate it was tuned at.
    this.bailScore += avgVel.length() * 12 * this.scoreMultiplier * dt * 60;

    // SETTLED / GET-UP (active-ragdoll pattern): when the body comes to rest,
    // a lightly-hurt body (<= 2 broken bones) gets up on its own; a wrecked
    // body stays down for the count and the crash-results flow takes over.
    let avgNodeSpeed = 0;
    this.nodes.forEach(n => { avgNodeSpeed += n.vel.length(); });
    avgNodeSpeed /= this.nodes.length;
    this.contactNow = this.nodes.some(n => n.isGrounded);

    // holdSettle: the keep-falling combo is still running, so the body
    // keeps simulating but settle / get-up / down-for-count are held.
    if (this.holdSettle) {
      this.settleTimer = 0;
    } else if (this.bailTimer > 1.5 && avgNodeSpeed < 1.1) {
      this.settleTimer += dt;
      if (this.settleTimer > 0.8 && !this.isSettled) {
        this.isSettled = true;
        if (this.getBrokenCount() <= (this.diveRollArmed ? 3 : 2)) {
          this.beginGetUp(terrainHeightFn);
        } else {
          this.isDownForCount = true;
        }
      }
    } else {
      this.settleTimer = 0;
    }
  }

  private beginGetUp(terrainHeightFn: (x: number, z: number) => number) {
    this.getUpFrom = this.nodes.map(n => n.pos.clone());
    const pelvis = this.nodes[2].pos;
    const g = this.groundHeightAt(pelvis.x, pelvis.z, pelvis.y + 0.55, terrainHeightFn, this.lastColliders);
    this.getUpAnchor.set(pelvis.x, g === -Infinity ? terrainHeightFn(pelvis.x, pelvis.z) : g, pelvis.z);
    // Face the way the torso is lying (chest -> pelvis horizontal direction)
    const chest = this.nodes[1].pos;
    const dx = pelvis.x - chest.x;
    const dz = pelvis.z - chest.z;
    this.getUpHeading = Math.hypot(dx, dz) > 0.05 ? Math.atan2(dx, dz) + Math.PI : this.characterHeading;
    this.getUpTimer = 0;
    soundEngine.playPoseSwoosh();
  }

  private driveGetUp(dt: number) {
    const DURATION = 1.5;
    this.getUpTimer += dt;
    const raw = Math.min(1, this.getUpTimer / DURATION);
    // Ease in-out; the first half rises to hands/knees height, second half stands
    const t = raw < 0.5 ? 2 * raw * raw : 1 - Math.pow(-2 * raw + 2, 2) / 2;
    const rotMat = new THREE.Matrix4().makeRotationY(this.getUpHeading);

    this.nodes.forEach((n, i) => {
      const offset = this.getStandingNodeOffset(n.name).applyMatrix4(rotMat);
      // Mid-way crouch: compress the standing pose toward the ground halfway
      if (raw < 0.5) offset.y *= 0.45 + raw * 0.6;
      const target = this.getUpAnchor.clone().add(offset);
      n.pos.lerpVectors(this.getUpFrom[i], target, t);
      n.prevPos.copy(n.pos);
      n.vel.set(0, 0, 0);
      n.acc.set(0, 0, 0);
    });

    if (raw >= 1) {
      this.getUpTimer = -1;
      this.isBailed = false;
      this.isSettled = false;
      this.isGrounded = true;
      this.currentPose = 'none';
      this.characterPos.copy(this.getUpAnchor);
      this.characterVel.set(0, 0, 0);
      this.characterHeading = this.getUpHeading;
      this.justStoodUp = true;
    }
  }

  /**
   * Hall of Meat pose targets in the torso frame (node index -> world
   * target). Muscles spring limbs toward these; targets are clamped to
   * anatomical reach from shoulder/hip so poses read big without ever
   * stretching a bone. Switching pose mid-fall just retargets springs,
   * so blending is inherent.
   */
  private poseTargetMap(): Map<number, THREE.Vector3> {
    const out = new Map<number, THREE.Vector3>();
    if (this.currentPose === 'none' && this.currentGesture === 'none') return out;
    const pelvis = this.nodes[2].pos, chest = this.nodes[1].pos, head = this.nodes[0].pos;
    const up = chest.clone().sub(pelvis);
    if (up.lengthSq() < 0.0001) up.set(0, 1, 0); else up.normalize();
    let side = this.nodes[5].pos.clone().sub(this.nodes[3].pos);
    side.addScaledVector(up, -side.dot(up));
    if (side.lengthSq() < 0.001) side.set(1, 0, 0); else side.normalize();
    const fwd = new THREE.Vector3().crossVectors(up, side).normalize();
    const at = (su: number, ss: number, sf: number, base: THREE.Vector3 = pelvis) =>
      base.clone().addScaledVector(up, su).addScaledVector(side, ss).addScaledVector(fwd, sf);
    // node ids: 4 handL 6 handR 8 footL 10 footR 11 elbowL 12 elbowR 7 kneeL 9 kneeR 0 head
    const P = (idx: number, v: THREE.Vector3) => out.set(idx, v);
    switch (this.currentPose) {
      case 'spread_eagle':
        P(4, at(0.45, -0.85, 0)); P(6, at(0.45, 0.85, 0));
        P(11, at(0.35, -0.55, -0.05)); P(12, at(0.35, 0.55, -0.05));
        P(8, at(-0.85, -0.5, 0)); P(10, at(-0.85, 0.5, 0));
        P(7, at(-0.45, -0.3, 0.05)); P(9, at(-0.45, 0.3, 0.05)); break;
      case 'starfish':
        P(4, at(0.8, -0.8, 0)); P(6, at(0.8, 0.8, 0));
        P(8, at(-0.85, -0.65, 0)); P(10, at(-0.85, 0.65, 0)); break;
      case 'cannonball':
        P(4, this.nodes[7].pos.clone()); P(6, this.nodes[9].pos.clone());
        P(8, at(-0.3, -0.16, 0.25)); P(10, at(-0.3, 0.16, 0.25));
        P(0, at(0.35, 0, 0.3, chest)); break;
      case 'tuck':
        P(4, this.nodes[8].pos.clone()); P(6, this.nodes[10].pos.clone());
        P(8, at(-0.25, -0.15, 0.3)); P(10, at(-0.25, 0.15, 0.3)); break;
      case 'praying_mantis':
        P(4, at(0.3, -0.1, 0.3, chest)); P(6, at(0.3, 0.1, 0.3, chest));
        P(11, at(-0.05, -0.4, 0.1, chest)); P(12, at(-0.05, 0.4, 0.1, chest));
        P(8, at(-0.3, -0.2, 0.3)); P(10, at(-0.3, 0.2, 0.3)); break;
      case 'torpedo':
        P(4, at(0.55, -0.08, 0, head)); P(6, at(0.55, 0.08, 0, head));
        P(8, at(-0.9, -0.09, 0)); P(10, at(-0.9, 0.09, 0)); break;
      case 'superman':
        P(4, at(0.4, -0.2, 0.45, head)); P(6, at(0.4, 0.2, 0.45, head));
        P(8, at(-0.9, -0.1, -0.05)); P(10, at(-0.9, 0.1, -0.05)); break;
      case 'coffin':
        P(4, at(0.25, 0.12, 0.25, chest)); P(6, at(0.25, -0.12, 0.25, chest));
        P(8, at(-0.9, -0.09, 0)); P(10, at(-0.9, 0.09, 0)); break;
      case 'judo_kick':
        P(10, at(-0.1, 0.15, 0.85)); P(8, at(-0.7, -0.2, -0.25));
        P(4, at(0.25, -0.45, 0.2, chest)); P(6, at(0.25, 0.45, 0.2, chest)); break;
      case 'scarecrow':
        P(4, at(0.35, -0.8, 0)); P(6, at(0.35, 0.8, 0));
        P(10, at(-0.3, 0.2, 0.35)); P(8, at(-0.9, -0.15, 0)); break;
      case 'back_scratcher':
        P(6, at(0.15, 0.1, -0.3, head)); P(4, at(-0.2, -0.55, 0));
        P(8, at(-0.9, -0.2, 0)); P(10, at(-0.9, 0.25, 0)); break;
      case 'daffy':
        P(8, at(-0.45, -0.1, 0.8)); P(10, at(-0.45, 0.1, -0.8));
        P(4, at(0.25, -0.75, 0)); P(6, at(0.25, 0.75, 0)); break;
      case 'layout':
        P(4, at(0.3, -0.7, -0.25)); P(6, at(0.3, 0.7, -0.25));
        P(8, at(-0.9, -0.09, -0.05)); P(10, at(-0.9, 0.09, -0.05)); break;
      case 'flying_squirrel':
        P(4, at(0.05, -0.85, 0)); P(6, at(0.05, 0.85, 0));
        P(8, at(-0.85, -0.5, 0)); P(10, at(-0.85, 0.5, 0)); break;
      case 'meat_hook':
        P(6, at(0.5, 0.15, 0, head)); P(4, at(-0.3, -0.45, 0));
        P(10, at(-0.4, 0.2, 0.3)); P(8, at(-0.85, -0.15, 0)); break;
    }
    // GESTURES merge over the pose for the hand nodes only (4 = L, 6 = R;
    // +side is the body's right). One or both hands up/out in torso frame.
    switch (this.currentGesture) {
      case 'shaka':      // both hands up and out
        P(4, at(0.5, -0.55, 0.1, chest)); P(6, at(0.5, 0.55, 0.1, chest)); break;
      case 'horns':      // both hands high, narrower
        P(4, at(0.65, -0.3, 0.05, chest)); P(6, at(0.65, 0.3, 0.05, chest)); break;
      case 'wave':       // right hand high, left hand down/out
        P(6, at(0.7, 0.35, 0.1, chest)); P(4, at(-0.35, -0.55, 0, chest)); break;
      case 'point':      // right hand points forward, left trails back
        P(6, at(0.15, 0.25, 0.65, chest)); P(4, at(-0.2, -0.5, -0.25, chest)); break;
      case 'fist_pump':  // right fist pumped up by the head, left down
        P(6, at(0.55, 0.28, 0.2, chest)); P(4, at(-0.4, -0.45, 0.05, chest)); break;
    }
    // Clamp targets to anatomical reach so muscles never fight the
    // rigid bone constraints (that fight read as floppy oscillation).
    const clampReach = (idx: number, anchor: THREE.Vector3, reach: number) => {
      const t = out.get(idx); if (!t) return;
      const d = t.clone().sub(anchor);
      if (d.length() > reach) out.set(idx, anchor.clone().addScaledVector(d.normalize(), reach));
    };
    clampReach(4, this.nodes[3].pos, 0.52);
    clampReach(6, this.nodes[5].pos, 0.52);
    clampReach(8, pelvis, 0.88);
    clampReach(10, pelvis, 0.88);
    return out;
  }

  private handleBoneImpact(node: RagdollNode, speed: number) {
    // Wave 2 hit reaction: struck limb recoils along its velocity.
    registerHit(this.wave2Flail, this.nodes.indexOf(node), speed,
      { x: -node.vel.x, y: Math.abs(node.vel.y) * 0.5 + 2, z: -node.vel.z });
    const bone = this.bones.find(b => b.id === node.boneId);
    if (!bone) return;

    const kineticEnergy = 0.5 * node.mass * (speed * speed);
    const damageToAdd = Math.min(100, Math.floor(kineticEnergy / 18));
    bone.damage = Math.min(100, bone.damage + damageToAdd);

    if (bone.damage >= 50 && !bone.isBroken) {
      bone.isBroken = true;
      bone.fractureType = bone.damage > 85 ? 'shattered' : bone.damage > 65 ? 'compound' : 'fracture';
      this.totalHospitalBill += bone.cost;
      this.scoreMultiplier += 0.4;
      if (this.poseHeldTime > 0.6) {
        // POSE HELD through the impact: Hall of Meat style bonus.
        this.scoreMultiplier += 0.3;
        this.bailScore += 2500;
      }
      this.bailScore += bone.cost * 1.5;

      soundEngine.playBoneSnap(bone.damage > 80 ? 'shatter' : 'heavy');
      soundEngine.playKaChing();
      this.slowMoBursts++; // GameCanvas turns each break into a bullet-time burst

      this.impactEvents.push({
        id: Date.now() + Math.random(),
        boneName: bone.name,
        force: Math.round(speed * 3.6), // km/h
        bill: bone.cost,
        position: [node.pos.x, node.pos.y, node.pos.z],
        timestamp: Date.now(),
      });
    } else {
      soundEngine.playImpactThud(Math.min(1, speed / 20));
    }
  }

  private updateMeshTransforms() {
    // 1. Update limb capsule orientations and lengths
    this.constraints.forEach((c, idx) => {
      const mesh = this.boneMeshes[`link_${idx}`];
      if (!mesh) return;

      const pA = this.nodes[c.nodeA].pos;
      const pB = this.nodes[c.nodeB].pos;
      const mid = pA.clone().add(pB).multiplyScalar(0.5);
      const dir = pB.clone().sub(pA);
      const len = dir.length();

      mesh.position.copy(mid);
      if (len > 0.001) {
        mesh.quaternion.setFromUnitVectors(new THREE.Vector3(0, 0, 1), dir.clone().normalize());
        mesh.scale.set(1, 1, len / c.restLength);
      }

      // If either joint is broken, tint bone mesh with pulsating injury glow
      const boneA = this.bones.find(b => b.id === this.nodes[c.nodeA].boneId);
      const boneB = this.bones.find(b => b.id === this.nodes[c.nodeB].boneId);
      const mat = mesh.material as THREE.MeshStandardMaterial;
      if ((boneA && boneA.isBroken) || (boneB && boneB.isBroken)) {
        mat.emissive.setHex(0xdc2626);
        mat.emissiveIntensity = 0.6;
      } else {
        mat.emissive.setHex(0x000000);
      }
    });

    // 2. Update joint spheres
    this.nodes.forEach((n, idx) => {
      const sphere = this.jointSpheres[idx];
      if (sphere) {
        sphere.position.copy(n.pos);
      }
    });

    // 3. Update vehicle position
    if (this.vehicle === 'bmx' && this.bikeMesh) {
      const bm = this.bikeMesh;
      if (!this.isBailed) {
        const f = this.bike.frame(this.characterPos, this.characterHeading);
        bm.group.position.copy(this.characterPos);
        bm.group.quaternion.copy(f.quaternion);
        bm.frontAssembly.rotation.y = -this.bike.steer;
        bm.wheelFront.rotation.x = -this.bike.wheelSpin;
        bm.wheelRear.rotation.x = -this.bike.wheelSpin;
        bm.crank.rotation.x = -(this.bike.crankAngle + Math.PI / 2);
      } else {
        // Rider ejected: bike tumbles away with its own momentum.
        const dt = 1 / 60;
        this.bikeTumbleVel.y -= 22 * dt;
        bm.group.position.addScaledVector(this.bikeTumbleVel, dt);
        if (bm.group.position.y < 0.3) {
          bm.group.position.y = 0.3;
          this.bikeTumbleVel.y = Math.abs(this.bikeTumbleVel.y) * 0.35;
          this.bikeTumbleVel.x *= 0.82; this.bikeTumbleVel.z *= 0.82;
          this.bikeTumbleRot.multiplyScalar(0.8);
        }
        bm.group.rotation.x += this.bikeTumbleRot.x * dt;
        bm.group.rotation.y += this.bikeTumbleRot.y * dt;
        bm.group.rotation.z += this.bikeTumbleRot.z * dt;
        bm.wheelFront.rotation.x -= dt * 6;
        bm.wheelRear.rotation.x -= dt * 6;
      }
      this.vehicleMeshGroup.position.set(0, 0, 0);
      this.vehicleMeshGroup.rotation.set(0, 0, 0);
    } else if (!this.isBailed && this.vehicle !== 'foot') {
      this.vehicleMeshGroup.position.copy(this.characterPos);
      this.vehicleMeshGroup.rotation.y = this.characterHeading;
      // Wave 2 vehicle animation: board flip/spin, pogo spring compression
      // + lean, unicycle wheel/crank spin + balance tilt.
      const deck = this.vehicleMeshGroup.getObjectByName('deck');
      if (deck && this.vehicle === 'skateboard') {
        deck.rotation.z = this.wave2Skate.boardFlip;
        deck.rotation.y = this.wave2Skate.boardSpin;
      }
      if (this.pogoMesh && this.vehicle === 'pogo') {
        const pp: any = pogoAnimPose(this.pogo, this.simTime);
        const spring = this.pogoMesh.getObjectByName('pogoSpring');
        if (spring) spring.scale.y = pp.springScaleY;
        this.pogoMesh.rotation.z = pp.tilt;
        this.pogoMesh.position.y = pp.shaftDrop;
      }
      if (this.unicycleMesh && this.vehicle === 'unicycle') {
        const wheel = this.unicycleMesh.getObjectByName('uniWheel');
        if (wheel) wheel.rotation.x = -this.unicycle.wheelSpin;
        const crank = this.unicycleMesh.getObjectByName('uniCrank');
        if (crank) crank.rotation.x = -this.unicycle.pedal;
        this.unicycleMesh.rotation.z = (unicycleAnimPose(this.unicycle, this.simTime) as any).tilt;
      }
    } else if (this.isBailed && this.vehicle !== 'foot') {
      // Vehicle rolls away during bail
      this.vehicleMeshGroup.position.lerp(this.nodes[8].pos, 0.1);
    }
  }

  /** Start a flip (only while bailed). One full rotation over ~0.85 s. */
  public startFlip(kind: FlipType) {
    if (!this.isBailed) return;
    const fwd = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));
    const right = new THREE.Vector3(-fwd.z, 0, fwd.x);
    let dir = 1;
    switch (kind) {
      case 'frontflip': this.flipAxis = right.clone(); dir = -1; break;
      case 'backflip': this.flipAxis = right.clone(); dir = 1; break;
      case 'barrel_roll': this.flipAxis = fwd.clone(); dir = 1; break;
      case 'sideflip': {
        this.flipAxis = fwd.clone(); dir = -1;
        // lateral hop into the flip
        this.nodes.forEach(n => { n.vel.addScaledVector(right, 2.2); });
        break;
      }
      case 'cork': this.flipAxis = right.clone().add(fwd).normalize(); dir = -1; break;
    }
    this.flipSpeed = dir * ((Math.PI * 2) / 0.85);
    this.flipRemaining = Math.PI * 2;
    soundEngine.playPoseSwoosh();
  }

  /** Gainer: running backflip — bail + backflip while keeping run speed. */
  public startGainer() {
    if (this.isBailed) return;
    this.triggerBail(new THREE.Vector3(0, 3.5, 0));
    this.startFlip('backflip');
  }

  /** Dive roll / breakfall: forward-axis roll that arms a kinder settle. */
  public startDiveRoll() {
    if (!this.isBailed) return;
    this.diveRollArmed = true;
    this.startFlip('barrel_roll');
  }

  /** Cheap ledge grab: pin the nearest hand to a collider top it is close to. */
  public tryLedgeGrab(colliders: Array<{ center: THREE.Vector3; size: THREE.Vector3 }>): boolean {
    if (!this.isBailed || this.ledgeHold) return false;
    for (const handIdx of [4, 6]) {
      const hand = this.nodes[handIdx];
      for (const obs of colliders) {
        const top = obs.center.y + obs.size.y / 2;
        const nearTop = Math.abs(hand.pos.y - top) < 0.75;
        const withinX = Math.abs(hand.pos.x - obs.center.x) < obs.size.x / 2 + 0.45;
        const withinZ = Math.abs(hand.pos.z - obs.center.z) < obs.size.z / 2 + 0.45;
        if (nearTop && withinX && withinZ) {
          this.ledgeHold = {
            node: handIdx,
            anchor: new THREE.Vector3(hand.pos.x, top + 0.06, hand.pos.z),
            timeLeft: 1.4,
          };
          soundEngine.playImpactThud(0.4);
          return true;
        }
      }
    }
    return false;
  }

  public releaseLedge() {
    this.ledgeHold = null;
  }

  /** Hide/show the primitive capsule dummy (real GLB character replaces it). */
  public setDummyVisible(v: boolean) {
    Object.values(this.boneMeshes).forEach(m => { m.visible = v; });
    this.jointSpheres.forEach(m => { m.visible = v; });
  }

  public getBrokenCount(): number {
    return this.bones.filter(b => b.isBroken).length;
  }
}
