import * as THREE from 'three';
import { BoneState, RagdollPose, ImpactEvent, VehicleType, FlipType, VaultType, BikeGrabType } from '../types/game';
import { BikeController, buildBikeMesh, BikeMesh } from '../game/bike';
import { soundEngine } from '../audio/soundEngine';

export interface RagdollNode {
  name: string;
  boneId: string;
  pos: THREE.Vector3;
  prevPos: THREE.Vector3;
  acc: THREE.Vector3;
  mass: number;
  radius: number;
  isGrounded: boolean;
}

export interface RagdollConstraint {
  nodeA: number;
  nodeB: number;
  restLength: number;
  stiffness: number;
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
  public muscleTension: number = 0.7;      // 0 = limp, 1 = stiff (player slider / - = keys)
  public poseHeldTime: number = 0;         // holding a pose through a break feeds the multiplier
  public lastBailType: 'board_bail' | 'foot_launch' | 'car_bail' | 'windshield' | 'bike_bail' | 'auto' = 'auto';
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
    this.nodes = [
      // 0: Head
      { name: 'Head', boneId: 'skull', pos: new THREE.Vector3(0, 1.75, 0), prevPos: new THREE.Vector3(0, 1.75, 0), acc: new THREE.Vector3(), mass: 4.5, radius: 0.16, isGrounded: false },
      // 1: Chest
      { name: 'Chest', boneId: 'ribcage', pos: new THREE.Vector3(0, 1.35, 0), prevPos: new THREE.Vector3(0, 1.35, 0), acc: new THREE.Vector3(), mass: 18, radius: 0.22, isGrounded: false },
      // 2: Pelvis
      { name: 'Pelvis', boneId: 'pelvis', pos: new THREE.Vector3(0, 0.95, 0), prevPos: new THREE.Vector3(0, 0.95, 0), acc: new THREE.Vector3(), mass: 16, radius: 0.20, isGrounded: false },
      // 3: L Shoulder
      { name: 'L Shoulder', boneId: 'l_clavicle', pos: new THREE.Vector3(-0.35, 1.32, 0), prevPos: new THREE.Vector3(-0.35, 1.32, 0), acc: new THREE.Vector3(), mass: 3, radius: 0.12, isGrounded: false },
      // 4: L Hand
      { name: 'L Hand', boneId: 'l_radius', pos: new THREE.Vector3(-0.65, 0.95, 0), prevPos: new THREE.Vector3(-0.65, 0.95, 0), acc: new THREE.Vector3(), mass: 2.2, radius: 0.11, isGrounded: false },
      // 5: R Shoulder
      { name: 'R Shoulder', boneId: 'r_clavicle', pos: new THREE.Vector3(0.35, 1.32, 0), prevPos: new THREE.Vector3(0.35, 1.32, 0), acc: new THREE.Vector3(), mass: 3, radius: 0.12, isGrounded: false },
      // 6: R Hand
      { name: 'R Hand', boneId: 'r_radius', pos: new THREE.Vector3(0.65, 0.95, 0), prevPos: new THREE.Vector3(0.65, 0.95, 0), acc: new THREE.Vector3(), mass: 2.2, radius: 0.11, isGrounded: false },
      // 7: L Knee
      { name: 'L Knee', boneId: 'l_femur', pos: new THREE.Vector3(-0.20, 0.52, 0), prevPos: new THREE.Vector3(-0.20, 0.52, 0), acc: new THREE.Vector3(), mass: 6.5, radius: 0.13, isGrounded: false },
      // 8: L Foot
      { name: 'L Foot', boneId: 'l_tibia', pos: new THREE.Vector3(-0.22, 0.08, 0), prevPos: new THREE.Vector3(-0.22, 0.08, 0), acc: new THREE.Vector3(), mass: 4.5, radius: 0.12, isGrounded: false },
      // 9: R Knee
      { name: 'R Knee', boneId: 'r_femur', pos: new THREE.Vector3(0.20, 0.52, 0), prevPos: new THREE.Vector3(0.20, 0.52, 0), acc: new THREE.Vector3(), mass: 6.5, radius: 0.13, isGrounded: false },
      // 10: R Foot
      { name: 'R Foot', boneId: 'r_tibia', pos: new THREE.Vector3(0.22, 0.08, 0), prevPos: new THREE.Vector3(0.22, 0.08, 0), acc: new THREE.Vector3(), mass: 4.5, radius: 0.12, isGrounded: false },
    ];

    // Distance links
    const addLink = (a: number, b: number, stiffness: number = 0.95) => {
      const dist = this.nodes[a].pos.distanceTo(this.nodes[b].pos);
      this.constraints.push({ nodeA: a, nodeB: b, restLength: dist, stiffness });
    };

    addLink(0, 1, 0.98); // Head - Chest
    addLink(1, 2, 0.98); // Chest - Pelvis (Spine)
    addLink(1, 3, 0.90); // Chest - L Shoulder
    addLink(3, 4, 0.90); // L Shoulder - L Hand
    addLink(1, 5, 0.90); // Chest - R Shoulder
    addLink(5, 6, 0.90); // R Shoulder - R Hand
    addLink(2, 7, 0.92); // Pelvis - L Knee
    addLink(7, 8, 0.92); // L Knee - L Foot
    addLink(2, 9, 0.92); // Pelvis - R Knee
    addLink(9, 10, 0.92); // R Knee - R Foot

    // Cross stabilizers for realistic torso stiffness
    addLink(3, 5, 0.85); // Clavicle across shoulders
    addLink(3, 2, 0.70); // Cross torso
    addLink(5, 2, 0.70); // Cross torso
    addLink(0, 2, 0.75); // Head to pelvis stiffness
  }

  private create3DVisuals() {
    this.meshGroup.clear();

    const skinMat = new THREE.MeshStandardMaterial({
      color: 0x27272a,
      roughness: 0.4,
      metalness: 0.2,
    });

    const suitMat = new THREE.MeshStandardMaterial({
      color: 0xe11d48, // Vibrant Hall of Meat stunt red
      roughness: 0.5,
      metalness: 0.1,
    });

    const helmetMat = new THREE.MeshStandardMaterial({
      color: 0x09090b,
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
  }

  public setVehicle(type: VehicleType) {
    const switched = this.vehicle !== type;
    this.vehicle = type;
    this.vehicleMeshGroup.visible = type !== 'foot';
    if (this.bikeMesh) this.bikeMesh.group.visible = type === 'bmx';
    if (type === 'bmx' && switched) {
      this.bike.reset();
      this.bike.speed = Math.hypot(this.characterVel.x, this.characterVel.z);
    }

    // Modify vehicle visual appearance if cart (bike has its own model)
    const deck = this.vehicleMeshGroup.getObjectByName('deck') as THREE.Mesh;
    if (deck) {
      deck.visible = type !== 'bmx';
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

    this.lastBailType = this.vehicle === 'cart' ? 'car_bail' : this.vehicle === 'bmx' ? 'bike_bail' : this.vehicle === 'skateboard' ? 'board_bail' : 'foot_launch';
    if (this.vehicle === 'bmx') {
      // Rider ejects, bike keeps its momentum and tumbles on its own.
      this.bikeTumbleVel.copy(this.characterVel).multiplyScalar(0.85);
      this.bikeTumbleVel.y = Math.max(this.bikeTumbleVel.y, 1.5);
      this.bikeTumbleRot.set((Math.random() - 0.5) * 9, (Math.random() - 0.5) * 6, (Math.random() - 0.5) * 9);
    }
    this.poseHeldTime = 0;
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

    const dt = 1 / 60;
    this.nodes.forEach(node => {
      const spread = new THREE.Vector3(
        (Math.random() - 0.5) * 3,
        (Math.random() - 0.5) * 3,
        (Math.random() - 0.5) * 3
      );
      node.prevPos.copy(node.pos).sub(baseVel.clone().add(spread).multiplyScalar(dt));
    });
  }

  /**
   * Resets character back to standing at a specific position
   */
  public resetTo(position: THREE.Vector3, heading: number = 0) {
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
    this.bike.reset();
    this.characterPos.copy(position);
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
    this.nodes.forEach(n => {
      n.pos.addVectors(position, this.getInitialNodeOffset(n.name));
      n.prevPos.copy(n.pos);
      n.acc.set(0, 0, 0);
      n.isGrounded = false;
    });

    this.updateMeshTransforms();
  }

  private getInitialNodeOffset(name: string): THREE.Vector3 {
    switch (name) {
      case 'Head': return new THREE.Vector3(0, 1.75, 0);
      case 'Chest': return new THREE.Vector3(0, 1.35, 0);
      case 'Pelvis': return new THREE.Vector3(0, 0.95, 0);
      case 'L Shoulder': return new THREE.Vector3(-0.35, 1.32, 0);
      case 'L Hand': return new THREE.Vector3(-0.60, 0.95, 0);
      case 'R Shoulder': return new THREE.Vector3(0.35, 1.32, 0);
      case 'R Hand': return new THREE.Vector3(0.60, 0.95, 0);
      case 'L Knee': return new THREE.Vector3(-0.20, 0.52, 0);
      case 'L Foot': return new THREE.Vector3(-0.22, 0.08, 0);
      case 'R Knee': return new THREE.Vector3(0.20, 0.52, 0);
      case 'R Foot': return new THREE.Vector3(0.22, 0.08, 0);
      default: return new THREE.Vector3(0, 1, 0);
    }
  }

  /**
   * Set Iconic Hall of Meat mid-air pose
   */
  public setPose(pose: RagdollPose) {
    if (this.currentPose === pose) return;
    this.currentPose = pose;
    soundEngine.playPoseSwoosh();
  }

  /**
   * Main Physics Step
   */
  public update(
    dt: number,
    input: { x: number; y: number; jump: boolean; sprint: boolean; yaw?: number },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{
      type: 'box' | 'cylinder' | 'ramp' | 'destructible';
      center: THREE.Vector3;
      size: THREE.Vector3;
      onBreak?: () => void;
      isBroken?: boolean;
    }>
  ) {
    const fixedDt = Math.min(dt, 0.033);

    if (!this.isBailed) {
      // 1. STANDING / RIDING / PARKOUR STATE
      this.updateStandingState(fixedDt, input, terrainHeightFn, obstacleColliders);
    } else {
      // 2. HALL OF MEAT RAGDOLL STATE
      this.updateRagdollState(fixedDt, input, terrainHeightFn, obstacleColliders);
    }

    this.updateMeshTransforms();
  }

  private updateStandingState(
    dt: number,
    input: { x: number; y: number; jump: boolean; sprint: boolean },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{ type: string; center: THREE.Vector3; size: THREE.Vector3; onBreak?: () => void }>
  ) {
    const groundY = terrainHeightFn(this.characterPos.x, this.characterPos.z);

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
        const offset = this.getInitialNodeOffset(n.name).clone().applyMatrix4(rotMatV);
        n.pos.addVectors(this.characterPos, offset);
        n.prevPos.copy(n.pos);
      });
      return;
    }

    // BIKES: dedicated two-wheel physics (pedal/brake, lean-steer, hop,
    // air pitch/roll + flips/grabs, landing-alignment crash -> bail).
    if (this.vehicle === 'bmx') {
      this.updateBikeState(dt, input, terrainHeightFn, obstacleColliders);
      return;
    }

    const speedMult = this.vehicle === 'cart' ? 2.5 : this.vehicle === 'skateboard' ? 1.8 : 1.0;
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
      this.strokeTimer -= dt;
      if (input.y > 0.05 && this.strokeTimer <= 0 && v < 7.5) {
        const dv = 1.75 * Math.pow(Math.max(0, 1 - v / 7.5), 0.6) * input.y;
        this.characterVel.x += forward.x * dv;
        this.characterVel.z += forward.z * dv;
        this.strokeTimer = 0.45;
        soundEngine.playJump('foot'); // soft push tick
      }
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
          this.vaultTo.y = terrainHeightFn(this.vaultTo.x, this.vaultTo.z);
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
    if (input.jump && this.isGrounded) {
      const jumpPower = this.vehicle === 'bmx' ? 14 : this.vehicle === 'skateboard' ? 6.8 : 9.5;
      this.characterVel.y = jumpPower;
      this.isGrounded = false;
      soundEngine.playJump(this.vehicle);
    }

    // Apply movement
    this.characterPos.addScaledVector(this.characterVel, dt);

    // Ground check
    if (this.characterPos.y <= groundY) {
      this.characterPos.y = groundY;
      // High fall impact check -> automatic bail!
      if (this.characterVel.y < -16) {
        this.triggerBail();
        return;
      }
      this.characterVel.y = 0;
      this.isGrounded = true;
      this.currentAirTime = 0;
    } else {
      this.isGrounded = false;
      this.currentAirTime += dt;
    }

    // Check collision with obstacles while riding -> crash bail!
    obstacleColliders.forEach(obs => {
      const dist = this.characterPos.distanceTo(obs.center);
      if (dist < (obs.size.x + obs.size.z) * 0.35) {
        if (Math.abs(this.characterPos.y - obs.center.y) < obs.size.y) {
          const speed = this.characterVel.length();
          if (speed > 4) {
            if (obs.onBreak) obs.onBreak();
            if (this.vehicle === 'cart' && speed > 11) {
              // WINDSHIELD EJECTION: hard head-on in the car throws the
              // driver forward through the windshield into a Hall of Meat run.
              const fwd = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));
              this.triggerBail(fwd.multiplyScalar(speed * 0.9).add(new THREE.Vector3(0, 7.5, 0)));
              this.lastBailType = 'windshield';
              this.slowMoBursts++; // dramatic bullet-time on the throw
            } else {
              this.triggerBail(new THREE.Vector3(0, 6, 0));
              this.lastBailType = 'auto';
            }
          }
        }
      }
    });

    // Sync ragdoll nodes to follow character smoothly
    const rotMat = new THREE.Matrix4().makeRotationY(this.characterHeading);
    this.nodes.forEach(n => {
      const offset = this.getInitialNodeOffset(n.name).clone().applyMatrix4(rotMat);
      n.pos.addVectors(this.characterPos, offset);
      n.prevPos.copy(n.pos);
    });
  }


  /** BIKES standing/riding state — delegates to BikeController. */
  private updateBikeState(
    dt: number,
    input: { x: number; y: number; jump: boolean; sprint: boolean },
    terrainHeightFn: (x: number, z: number) => number,
    obstacleColliders: Array<{ type: string; center: THREE.Vector3; size: THREE.Vector3; onBreak?: () => void }>
  ) {
    const headingRef = { value: this.characterHeading };
    const events = this.bike.update(dt, input, this.characterPos, this.characterVel, headingRef, terrainHeightFn);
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

    // Obstacle crash while riding (same contract as other vehicles):
    // clipping something solid at speed ejects the rider.
    for (const obs of obstacleColliders) {
      const dist = this.characterPos.distanceTo(obs.center);
      if (dist < (obs.size.x + obs.size.z) * 0.35 && Math.abs(this.characterPos.y - obs.center.y) < obs.size.y) {
        if (Math.abs(this.bike.speed) > 4.5) {
          if (obs.onBreak) obs.onBreak();
          const fwd = new THREE.Vector3(-Math.sin(this.characterHeading), 0, -Math.cos(this.characterHeading));
          this.triggerBail(fwd.multiplyScalar(this.bike.speed * 0.6).add(new THREE.Vector3(0, 5.5, 0)));
          this.lastBailType = 'bike_bail';
          return;
        }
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
      'L Knee': pelvis.clone().lerp(f.pedalL, 0.55).add(new THREE.Vector3(0, 0.06, 0)),
      'R Knee': pelvis.clone().lerp(f.pedalR, 0.55).add(new THREE.Vector3(0, 0.06, 0)),
      'L Foot': f.pedalL, 'R Foot': f.pedalR,
    };
    if (this.bike.grab === 'one_hand') targets['R Hand'] = head.clone().add(new THREE.Vector3(0.35, 0.25, 0));
    if (this.bike.grab === 'seat_grab') targets['R Hand'] = f.seat.clone().add(new THREE.Vector3(0.08, 0.05, 0));
    if (this.bike.grab === 'tire_grab') targets['R Hand'] = f.rearTire.clone().add(new THREE.Vector3(0.1, 0.12, 0));
    this.nodes.forEach(n => {
      const t = targets[n.name];
      if (t) { n.pos.copy(t); n.prevPos.copy(t); }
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
    if (this.currentPose !== 'none') this.poseHeldTime += dt; else this.poseHeldTime = 0;

    // FLIPS: rotate the whole body around the pelvis on the flip axis.
    if (this.flipRemaining > 0 && this.flipAxis) {
      const step = Math.sign(this.flipSpeed) * Math.min(Math.abs(this.flipSpeed) * dt, this.flipRemaining);
      const center = this.nodes[2].pos;
      this.nodes.forEach(n => {
        n.pos.sub(center).applyAxisAngle(this.flipAxis!, step).add(center);
        n.prevPos.sub(center).applyAxisAngle(this.flipAxis!, step).add(center);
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
        if (Math.abs(pitch) > 0.0001) { n.pos.sub(center).applyAxisAngle(right, pitch).add(center); n.prevPos.sub(center).applyAxisAngle(right, pitch).add(center); }
        if (Math.abs(roll) > 0.0001) { n.pos.sub(center).applyAxisAngle(fwd, roll).add(center); n.prevPos.sub(center).applyAxisAngle(fwd, roll).add(center); }
        if (Math.abs(yawA) > 0.0001) { n.pos.sub(center).applyAxisAngle(new THREE.Vector3(0, 1, 0), yawA).add(center); n.prevPos.sub(center).applyAxisAngle(new THREE.Vector3(0, 1, 0), yawA).add(center); }
      });
    }

    // Gravity & Air Steering Forces
    const gravity = new THREE.Vector3(0, -22, 0);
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
      this.driveGetUp(dt);
      this.characterPos.copy(this.nodes[1].pos);
      this.characterVel.set(0, 0, 0);
      return;
    }

    // 1. Verlet Integration
    this.nodes.forEach((node, idx) => {
      node.acc.copy(gravity);
      node.acc.add(steerForce);

      // Apply air pose spring tensions
      this.applyPoseForces(node);

      // MUSCLES (active-ragdoll pattern): the body protects itself while falling.
      if (idx === 0) {
        // Head protection: neck muscles hold the head on the spine axis,
        // strength fades as the cervical bone takes damage.
        const chest = this.nodes[1].pos;
        const pelvis = this.nodes[2].pos;
        const axis = chest.clone().sub(pelvis).normalize();
        const target = chest.clone().addScaledVector(axis, 0.42);
        const pull = target.sub(node.pos).multiplyScalar(30 * this.muscleStrength('cervical') * (0.25 + 0.75 * this.muscleTension));
        node.acc.add(pull);
      }
      if (idx === 4 || idx === 6) {
        // Arm reach: while falling fast and close to the ground, hands reach
        // down to break the fall — weaker as the arm bones take damage.
        const fallSpeed = (node.prevPos.y - node.pos.y) / Math.max(dt, 0.001);
        const heightAboveGround = node.pos.y - terrainHeightFn(node.pos.x, node.pos.z);
        if (fallSpeed > 2 && heightAboveGround < 2.4) {
          node.acc.y -= 22 * this.muscleStrength(node.boneId) * (0.25 + 0.75 * this.muscleTension);
        }
      }

      const vel = node.pos.clone().sub(node.prevPos).multiplyScalar(0.985); // 0.985 air friction
      node.prevPos.copy(node.pos);
      node.pos.add(vel).addScaledVector(node.acc, dt * dt);
      node.acc.set(0, 0, 0);
    });

    // 2. Solve Constraints (Distance & Body Stiffness) - 5 iterations for stability
    for (let iter = 0; iter < 5; iter++) {
      this.constraints.forEach(c => {
        const nodeA = this.nodes[c.nodeA];
        const nodeB = this.nodes[c.nodeB];
        const delta = nodeB.pos.clone().sub(nodeA.pos);
        const dist = delta.length();
        if (dist === 0) return;

        // Target length can shift based on current pose (e.g. cannonball tucks limbs closer)
        let targetLength = c.restLength;
        if (this.currentPose === 'cannonball' || this.currentPose === 'tuck' || this.currentPose === 'praying_mantis') {
          // Tucked / fetal
          targetLength = c.restLength * 0.65;
        } else if (this.currentPose === 'spread_eagle' || this.currentPose === 'starfish' || this.currentPose === 'layout' || this.currentPose === 'coffin' || this.currentPose === 'superman' || this.currentPose === 'daffy') {
          targetLength = c.restLength * 1.15;
        }

        const diff = (dist - targetLength) / dist;
        const totalMass = nodeA.mass + nodeB.mass;
        // Muscle tone: a link between two healthy bones stays firm; a link
        // touching a broken bone goes floppy (active-ragdoll muscle pattern).
        const tone = (0.5 + 0.5 * Math.min(this.muscleStrength(nodeA.boneId), this.muscleStrength(nodeB.boneId))) * (0.35 + 0.65 * this.muscleTension);
        const factorA = (nodeB.mass / totalMass) * c.stiffness * tone * 0.5;
        const factorB = (nodeA.mass / totalMass) * c.stiffness * tone * 0.5;

        nodeA.pos.addScaledVector(delta, diff * factorA);
        nodeB.pos.addScaledVector(delta, -diff * factorB);
      });

      // 3. Collision with Terrain & Hard Surfaces
      this.nodes.forEach(node => {
        const groundY = terrainHeightFn(node.pos.x, node.pos.z);
        if (node.pos.y - node.radius < groundY) {
          const impactSpeed = (node.prevPos.y - node.pos.y) / dt;
          node.pos.y = groundY + node.radius;

          // Friction on contact with ground
          const vx = (node.pos.x - node.prevPos.x) * 0.75;
          const vz = (node.pos.z - node.prevPos.z) * 0.75;
          node.prevPos.x = node.pos.x - vx;
          node.prevPos.z = node.pos.z - vz;

          // Check Bone Fracture Impulse
          if (impactSpeed > 7.5) {
            this.handleBoneImpact(node, impactSpeed);
          }
          node.isGrounded = true;
        } else {
          node.isGrounded = false;
        }

        // Collision with Obstacles & Destructibles
        obstacleColliders.forEach(obs => {
          if (obs.isBroken) return;
          const dx = Math.abs(node.pos.x - obs.center.x);
          const dy = Math.abs(node.pos.y - obs.center.y);
          const dz = Math.abs(node.pos.z - obs.center.z);

          const hx = obs.size.x / 2;
          const hy = obs.size.y / 2;
          const hz = obs.size.z / 2;

          if (dx < hx + node.radius && dy < hy + node.radius && dz < hz + node.radius) {
            // Impact!
            const vel = node.pos.clone().sub(node.prevPos).divideScalar(dt);
            const speed = vel.length();

            // Destructible trigger (shatter glass, collapse scaffolding, blow barrel)
            if (obs.type === 'destructible' && obs.onBreak) {
              obs.onBreak();
              this.scoreMultiplier += 0.5;
              this.bailScore += 5000;
            }

            // Bounce impulse
            node.pos.y = obs.center.y + hy + node.radius + 0.1;
            node.prevPos.y = node.pos.y + 0.2;

            if (speed > 8) {
              this.handleBoneImpact(node, speed);
            }
          }
        });
      });
    }

    // LEDGE HOLD: a grabbed hand stays pinned to its anchor while the body
    // hangs from it, until the hold timer runs out or the player releases.
    if (this.ledgeHold) {
      this.ledgeHold.timeLeft -= dt;
      const hn = this.nodes[this.ledgeHold.node];
      hn.pos.copy(this.ledgeHold.anchor);
      hn.prevPos.copy(this.ledgeHold.anchor);
      if (this.ledgeHold.timeLeft <= 0) this.ledgeHold = null;
    }

    // Update center position for camera tracking
    this.characterPos.copy(this.nodes[1].pos);
    const avgVel = this.nodes[1].pos.clone().sub(this.nodes[1].prevPos).divideScalar(dt);
    this.characterVel.copy(avgVel);

    // Update flight distance & stats
    this.totalFlightDist = this.bailStartPos.distanceTo(this.characterPos);
    this.bailScore += Math.floor(avgVel.length() * 12 * this.scoreMultiplier);

    // SETTLED / GET-UP (active-ragdoll pattern): when the body comes to rest,
    // a lightly-hurt body (<= 2 broken bones) gets up on its own; a wrecked
    // body stays down for the count and the crash-results flow takes over.
    let avgNodeSpeed = 0;
    this.nodes.forEach(n => {
      avgNodeSpeed += n.pos.clone().sub(n.prevPos).length() / Math.max(dt, 0.001);
    });
    avgNodeSpeed /= this.nodes.length;

    if (this.bailTimer > 1.5 && avgNodeSpeed < 1.1) {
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
    this.getUpAnchor.set(pelvis.x, terrainHeightFn(pelvis.x, pelvis.z), pelvis.z);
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
      const offset = this.getInitialNodeOffset(n.name).clone().applyMatrix4(rotMat);
      // Mid-way crouch: compress the standing pose toward the ground halfway
      if (raw < 0.5) offset.y *= 0.45 + raw * 0.6;
      const target = this.getUpAnchor.clone().add(offset);
      n.pos.lerpVectors(this.getUpFrom[i], target, t);
      n.prevPos.copy(n.pos);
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

  private applyPoseForces(node: RagdollNode) {
    if (this.currentPose === 'cannonball') {
      // Pull hands and feet inwards toward pelvis
      const center = this.nodes[2].pos;
      const toCenter = center.clone().sub(node.pos).normalize().multiplyScalar(15);
      node.acc.add(toCenter);
    } else if (this.currentPose === 'spread_eagle') {
      // Push limbs out laterally
      if (node.name.includes('L Hand') || node.name.includes('L Foot')) {
        node.acc.x -= 20;
      } else if (node.name.includes('R Hand') || node.name.includes('R Foot')) {
        node.acc.x += 20;
      }
    } else if (this.currentPose === 'torpedo') {
      // Streamline limbs
      if (node.name.includes('Hand')) {
        node.acc.y -= 15;
      }
    } else if (this.currentPose === 'judo_kick') {
      // Front dropkick
      if (node.name.includes('R Foot')) {
        node.acc.z -= 35;
        node.acc.y += 18;
      }
    } else if (this.currentPose === 'daffy') {
      // Legs split front/back along the travel axis
      if (node.name.includes('L Foot')) node.acc.z += 22;
      if (node.name.includes('R Foot')) node.acc.z -= 22;
    } else if (this.currentPose === 'scarecrow') {
      // Arms out, one knee up
      if (node.name.includes('L Hand')) node.acc.x -= 16;
      if (node.name.includes('R Hand')) node.acc.x += 16;
      if (node.name.includes('R Knee') || node.name.includes('R Foot')) node.acc.y += 14;
    } else if (this.currentPose === 'back_scratcher') {
      // One hand reaches behind the head
      if (node.name.includes('R Hand')) {
        node.acc.y += 20;
        node.acc.z += 10;
      }
    }
  }

  private handleBoneImpact(node: RagdollNode, speed: number) {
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
        this.nodes.forEach(n => { n.prevPos.addScaledVector(right, -0.09); });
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
