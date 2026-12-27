/**
 * Real-character driver for Breakbones.
 *
 * Loads one of the boss's own exported game GLBs and drives its skeleton
 * from the ragdoll physics nodes every frame: mapped bones are positioned
 * on the ragdoll joints (parent-first) and aimed at their child joint, so
 * the skinned model IS the tumbling body — launching, posing, flipping and
 * crashing with the physics, not a statue next to it.
 *
 * Pose shaping (Hall of Meat bail poses + skate grabs) is our own work:
 * hand/foot/head targets are moved in the torso frame and eased every
 * frame, so switching pose mid-fall blends smoothly.
 */
import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { RagdollPhysics } from '../physics/ragdoll';
import { RagdollPose, GrabType } from '../types/game';

export interface CharacterDef {
  id: string;
  name: string;
  team: string;
  file: string;
  note: string;
}

export const CHARACTERS: CharacterDef[] = [
  { id: 'laura', name: 'Laura Matsuda', team: 'Atlanta Alphas', file: 'models/laura_matsuda.glb', note: '5.6 MB · 200-joint rig · proven in the league game' },
  { id: 'karlach', name: 'Karlach “Mama K”', team: 'HellHounds', file: 'models/karlach.glb', note: '22 MB · 180-joint rig · HellHounds captain' },
];

type Role =
  | 'pelvis' | 'spine' | 'chest' | 'neck' | 'head'
  | 'upperArmL' | 'foreArmL' | 'handL' | 'upperArmR' | 'foreArmR' | 'handR'
  | 'thighL' | 'shinL' | 'footL' | 'thighR' | 'shinR' | 'footR';

const ROLE_PATTERNS: Record<Role, string[]> = {
  pelvis: ['pelvis', 'hips'],
  spine: ['spine_01', 'spine01', 'spine'],
  chest: ['spine_03', 'spine03', 'spine2', 'chest'],
  neck: ['neck_01', 'neck01', 'neck'],
  head: ['head'],
  upperArmL: ['upperarm_l', 'leftarm'],
  foreArmL: ['lowerarm_l', 'leftforearm'],
  handL: ['hand_l', 'lefthand'],
  upperArmR: ['upperarm_r', 'rightarm'],
  foreArmR: ['lowerarm_r', 'rightforearm'],
  handR: ['hand_r', 'righthand'],
  thighL: ['thigh_l', 'leftupleg'],
  shinL: ['calf_l', 'leftleg'],
  footL: ['foot_l', 'leftfoot'],
  thighR: ['thigh_r', 'rightupleg'],
  shinR: ['calf_r', 'rightleg'],
  footR: ['foot_r', 'rightfoot'],
};

// Aim chains: each bone aims at the next bone in its chain.
const CHAINS: Role[][] = [
  ['pelvis', 'spine', 'chest', 'neck', 'head'],
  ['upperArmL', 'foreArmL', 'handL'],
  ['upperArmR', 'foreArmR', 'handR'],
  ['thighL', 'shinL', 'footL'],
  ['thighR', 'shinR', 'footR'],
];

// GLTFLoader sanitizes names (mixamorig:LeftArm -> mixamorigLeftArm,
// DEF-teeth.T -> DEF-teethT), so strip the prefix with or without colon.
const norm = (n: string) => n.toLowerCase().replace(/^mixamorig:?/, '').replace(/[^a-z0-9_]/g, '');

export class CharacterModel {
  public group: THREE.Group = new THREE.Group();
  public ready = false;
  public failed = false;

  private bones = new Map<Role, THREE.Bone>();
  private order: THREE.Bone[] = [];
  private aimChild = new Map<THREE.Bone, THREE.Bone>();
  private restWorldQuat = new Map<THREE.Bone, THREE.Quaternion>();
  private restDir = new Map<THREE.Bone, THREE.Vector3>();
  private restWorldPos = new Map<Role, THREE.Vector3>();
  private boneLen = new Map<string, number>();       // rest joint-to-joint lengths (world)
  private socketOffset = new Map<Role, THREE.Vector3>(); // shoulder/hip sockets in torso-frame coords
  private restBasisQ = new THREE.Quaternion();        // rest torso frame orientation
  private shaped = new Map<string, THREE.Vector3>(); // eased pose targets (hands/feet/head)
  private tauntTimer = 0;
  private walkPhase = 0;
  private origColors = new Map<THREE.Material, THREE.Color>();

  async load(def: CharacterDef): Promise<void> {
    try {
      const loader = new GLTFLoader();
      const gltf = await loader.loadAsync(def.file);
      this.group.add(gltf.scene);

      // Collect skeleton bones by role
      const allBones: THREE.Bone[] = [];
      gltf.scene.traverse(o => { if ((o as THREE.Bone).isBone) allBones.push(o as THREE.Bone); });
      const byNorm = new Map<string, THREE.Bone>();
      allBones.forEach(b => byNorm.set(norm(b.name), b));

      (Object.keys(ROLE_PATTERNS) as Role[]).forEach(role => {
        for (const pat of ROLE_PATTERNS[role]) {
          const b = byNorm.get(norm(pat));
          if (b) { this.bones.set(role, b); break; }
        }
      });

      const needed: Role[] = ['pelvis', 'chest', 'head', 'upperArmL', 'handL', 'upperArmR', 'handR', 'thighL', 'footL', 'thighR', 'footR'];
      const missing = needed.filter(r => !this.bones.has(r));
      if (missing.length > 0) throw new Error('missing bones: ' + missing.join(','));

      // HIERARCHY REPAIR (model-integrity audit 2026-12-14 — THE root
      // cause of messed-up models). Laura's and Karlach's exports parent
      // most bones FLAT to the armature/root instead of chaining them:
      // Laura's face, DEF-pelvis, clavicles, breasts, thighs and upper
      // arms hang off the Armature; Karlach's spine, arms and legs all
      // hang off a non-deforming 'hip' root. Rotation-only driving then
      // moves the mapped bones while everything else stays anchored at
      // spawn — face left behind, hips/shoulders torn, limbs disassembled.
      // Fix without touching the source file: re-parent with attach(),
      // which preserves each bone's rest world transform exactly, so
      // bind pose and skinning are unchanged (counts in == counts out);
      // only the chain the driver rotates through becomes anatomical.
      this.group.updateMatrixWorld(true);
      const mapped = new Set(this.bones.values());
      const ancestors = (b: THREE.Bone): THREE.Object3D[] => {
        const out: THREE.Object3D[] = []; let p = b.parent;
        while (p) { out.push(p); p = p.parent; } return out;
      };
      // 1) Chain repair: each role bone must descend from the previous
      //    role in its chain (upperArm from chest/clavicle, calf from
      //    thigh, hand from foreArm, ...).
      const clavicle = (side: 'l' | 'r') => byNorm.get('clavicle_' + side);
      const chainParent: Partial<Record<Role, Role>> = {
        spine: 'pelvis', chest: 'spine', neck: 'chest', head: 'neck',
        foreArmL: 'upperArmL', handL: 'foreArmL', foreArmR: 'upperArmR', handR: 'foreArmR',
        thighL: 'pelvis', shinL: 'thighL', footL: 'shinL',
        thighR: 'pelvis', shinR: 'thighR', footR: 'shinR',
      };
      (Object.keys(chainParent) as Role[]).forEach(role => {
        const bone = this.bones.get(role);
        const parentBone = this.bones.get(chainParent[role]!);
        if (bone && parentBone && !ancestors(bone).includes(parentBone)) {
          parentBone.attach(bone);
        }
      });
      (['upperArmL', 'upperArmR'] as Role[]).forEach(role => {
        const bone = this.bones.get(role)!;
        const chest = this.bones.get('chest')!;
        if (!ancestors(bone).includes(chest)) {
          const clav = clavicle(role.endsWith('L') ? 'l' : 'r');
          (clav ?? chest).attach(bone);
        }
      });
      // 2) Orphan repair: any bone whose chain contains NO mapped bone
      //    (face, DEF-pelvis, clavicles, breasts...) attaches to the
      //    mapped bone it belongs to — name overrides first, then
      //    nearest mapped bone by rest position.
      this.group.updateMatrixWorld(true);
      const wpOf = (b: THREE.Object3D) => { const v = new THREE.Vector3(); b.getWorldPosition(v); return v; };
      const mappedList = [...this.bones.entries()];
      allBones.forEach(bone => {
        if (mapped.has(bone)) return;
        if (ancestors(bone).some(a => mapped.has(a as THREE.Bone))) return;
        const n = norm(bone.name);
        let target: THREE.Bone | undefined;
        if (n.includes('clavicle')) target = this.bones.get('chest');
        else if (n.includes('pelvis') || n.includes('hip')) target = this.bones.get('pelvis');
        else if (n.includes('breast') || n.includes('pectoral')) target = this.bones.get('chest');
        if (!target) {
          const bp = wpOf(bone);
          let best = Infinity;
          mappedList.forEach(([, mb]) => {
            const d = bp.distanceTo(wpOf(mb));
            if (d < best) { best = d; target = mb; }
          });
        }
        // Never attach a bone under its own descendant (Karlach's 'hip'
        // root is pelvis's parent — attaching it to pelvis cycles).
        if (target && !ancestors(target).includes(bone)) target.attach(bone);
      });
      this.group.updateMatrixWorld(true);

      // Scale uniformly by HEAD-BONE height (physics head node sits at
      // 1.70 m; head bone ~1.62 m on a standing body). Total-height
      // scaling shrank Karlach by her horns and stretched Laura, so
      // legs/torso disagreed with the physics body and feet floated.
      const headY = wpOf(this.bones.get('head')!).y;
      const s = headY > 0.2 ? 1.62 / headY : 1;
      this.group.scale.setScalar(s);
      this.group.updateMatrixWorld(true);

      // Parent-first order by hierarchy depth
      const depth = (b: THREE.Object3D): number => { let d = 0; let p = b.parent; while (p) { d++; p = p.parent; } return d; };
      this.order = [...this.bones.values()].sort((a, b) => depth(a) - depth(b));

      // Aim map + rest orientations/directions in world space
      CHAINS.forEach(chain => {
        for (let i = 0; i < chain.length - 1; i++) {
          const a = this.bones.get(chain[i]);
          const b = this.bones.get(chain[i + 1]);
          if (a && b) this.aimChild.set(a, b);
        }
      });
      const wp = new THREE.Vector3(); const wq = new THREE.Quaternion();
      this.order.forEach(b => {
        b.getWorldQuaternion(wq);
        this.restWorldQuat.set(b, wq.clone());
      });
      this.aimChild.forEach((child, bone) => {
        const pa = new THREE.Vector3(); const pb = new THREE.Vector3();
        bone.getWorldPosition(pa); child.getWorldPosition(pb);
        this.restDir.set(bone, pb.sub(pa).normalize());
      });

      // Rest joint positions + true bone lengths. The driver NEVER moves a
      // descendant bone's position again (that is what stretched the mesh:
      // joints were teleported to physics targets whose spacing did not
      // match the skeleton). Only socket roots (pelvis, shoulders, hips —
      // parented to the armature on these rigs) get positioned; every
      // other bone is rotation-only, aimed by two-bone IK.
      this.bones.forEach((bone, role) => {
        const p = new THREE.Vector3();
        bone.getWorldPosition(p);
        this.restWorldPos.set(role, p);
      });
      const len = (a: Role, b: Role) => {
        const pa = this.restWorldPos.get(a), pb = this.restWorldPos.get(b);
        if (pa && pb) this.boneLen.set(a + '>' + b, pa.distanceTo(pb));
      };
      len('upperArmL', 'foreArmL'); len('foreArmL', 'handL');
      len('upperArmR', 'foreArmR'); len('foreArmR', 'handR');
      len('thighL', 'shinL'); len('shinL', 'footL');
      len('thighR', 'shinR'); len('shinR', 'footR');
      len('pelvis', 'chest'); len('chest', 'head');

      // Rest torso frame (side = her left->right? use shoulder line R-L so
      // +side points to her right, matching drive()'s side vector).
      const rp = this.restWorldPos.get('pelvis')!;
      const rc = this.restWorldPos.get('chest')!;
      const rUp = rc.clone().sub(rp).normalize();
      const rSideRaw = (this.restWorldPos.get('upperArmR') ?? rc).clone()
        .sub(this.restWorldPos.get('upperArmL') ?? rp);
      let rSide = rSideRaw.addScaledVector(rUp, -rSideRaw.dot(rUp));
      if (rSide.lengthSq() < 0.001) rSide.set(1, 0, 0); else rSide.normalize();
      const rFwd = new THREE.Vector3().crossVectors(rUp, rSide).normalize();
      // Re-orthogonalize side so the basis is a pure rotation
      rSide = new THREE.Vector3().crossVectors(rFwd, rUp).normalize();
      const restBasis = new THREE.Matrix4().makeBasis(rSide, rUp, rFwd.clone().negate());
      this.restBasisQ.setFromRotationMatrix(restBasis);
      const toFrame = (world: THREE.Vector3, origin: THREE.Vector3) => {
        const d = world.clone().sub(origin);
        return new THREE.Vector3(d.dot(rSide), d.dot(rUp), d.dot(rFwd));
      };
      // Shoulder sockets measured from chest, hip sockets from pelvis
      (['upperArmL', 'upperArmR'] as Role[]).forEach(r => {
        const p = this.restWorldPos.get(r); if (p) this.socketOffset.set(r, toFrame(p, rc));
      });
      (['thighL', 'thighR'] as Role[]).forEach(r => {
        const p = this.restWorldPos.get(r); if (p) this.socketOffset.set(r, toFrame(p, rp));
      });

      // Shadows on the real model
      gltf.scene.traverse(o => {
        const m = o as THREE.Mesh;
        if (m.isMesh || (m as unknown as THREE.SkinnedMesh).isSkinnedMesh) {
          m.castShadow = true; m.receiveShadow = false;
          // Eye-check Dec 26 (Muse Fringe): skinned meshes sit at the group
          // origin while bones carry the body metres away, so the default
          // bounding-sphere cull hid the WHOLE rider (board/unicycle rode
          // alone). Skinned character meshes must never frustum-cull.
          m.frustumCulled = false;
        }
      });

      this.ready = true;
    } catch (e) {
      console.error('CharacterModel load failed:', e);
      this.failed = true;
    }
  }

  debugBones(): Record<string, number[]> {
    const out: Record<string, number[]> = {};
    const root = this.bones.get('pelvis');
    if (!root) return out;
    const v = new THREE.Vector3();
    const walk = (b: THREE.Bone) => {
      b.getWorldPosition(v);
      out[b.name] = [Math.round(v.x * 100) / 100, Math.round(v.y * 100) / 100, Math.round(v.z * 100) / 100];
      b.children.forEach((c) => { if ((c as THREE.Bone).isBone) walk(c as THREE.Bone); });
    };
    walk(root);
    return out;
  }

  /** Tint outfit materials (Top/Pants/Cloth...) — cheap material swap only. */
  setTint(hex: string | null) {
    this.group.traverse(o => {
      const mesh = o as THREE.Mesh;
      if (!mesh.isMesh) return;
      const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material];
      mats.forEach(mat => {
        const std = mat as THREE.MeshStandardMaterial;
        if (!std || !('color' in std)) return;
        if (!this.origColors.has(std)) this.origColors.set(std, std.color.clone());
        const orig = this.origColors.get(std)!;
        if (hex && /top|pants|cloth|bottoms|barbarian|shorts|shirt/i.test(std.name || '')) {
          std.color.copy(orig).lerp(new THREE.Color(hex), 0.65);
        } else {
          std.color.copy(orig);
        }
      });
    });
  }

  startTaunt() { this.tauntTimer = 1.4; }

  /** Drive the skeleton from the ragdoll for this frame. */
  drive(rag: RagdollPhysics, pose: RagdollPose, grab: GrabType, dt: number, time: number) {
    if (!this.ready) return;
    const N = rag.nodes;
    const pelvis = N[2].pos, chest = N[1].pos, head = N[0].pos;

    // Torso frame from the BODY itself (shoulder line + spine), so it
    // tracks the tumble instead of the heading. +side = her right.
    const up = chest.clone().sub(pelvis);
    if (up.lengthSq() < 0.0001) up.set(0, 1, 0); else up.normalize();
    let side = N[5].pos.clone().sub(N[3].pos);
    side.addScaledVector(up, -side.dot(up));
    if (side.lengthSq() < 0.001) {
      const fwdGuess = new THREE.Vector3(-Math.sin(rag.characterHeading), 0, -Math.cos(rag.characterHeading));
      side = new THREE.Vector3().crossVectors(fwdGuess, up);
      if (side.lengthSq() < 0.001) side.set(1, 0, 0);
    }
    side.normalize();
    const fwd = new THREE.Vector3().crossVectors(up, side).normalize();
    // Current torso orientation as a quaternion (basis: side, up, -fwd)
    const basisQ = new THREE.Quaternion().setFromRotationMatrix(
      new THREE.Matrix4().makeBasis(side, up, fwd.clone().negate()));
    const basisDelta = basisQ.clone().multiply(this.restBasisQ.clone().invert());
    const socketAt = (role: Role, origin: THREE.Vector3) => {
      const o = this.socketOffset.get(role);
      if (!o) return origin.clone();
      return origin.clone().addScaledVector(side, o.x).addScaledVector(up, o.y).addScaledVector(fwd, o.z);
    };
    const at = (su: number, ss: number, sf: number, base: THREE.Vector3 = pelvis) =>
      base.clone().addScaledVector(up, su).addScaledVector(side, ss).addScaledVector(fwd, sf);

    // Base targets straight from the physics nodes
    const T = new Map<Role, THREE.Vector3>();
    T.set('pelvis', pelvis.clone());
    T.set('spine', pelvis.clone().lerp(chest, 0.45));
    T.set('chest', chest.clone());
    T.set('neck', chest.clone().lerp(head, 0.55));
    T.set('head', head.clone());
    // Shoulder/hip sockets sit where HER skeleton puts them (rest offsets
    // in the torso frame) — the old code pinned them to physics nodes
    // spaced wider than the model, stretching shoulders and hips apart.
    T.set('upperArmL', socketAt('upperArmL', chest));
    T.set('upperArmR', socketAt('upperArmR', chest));
    const elbow = (sh: THREE.Vector3, ha: THREE.Vector3, sgn: number) =>
      sh.clone().lerp(ha, 0.5).addScaledVector(side, sgn * 0.07).addScaledVector(fwd, -0.09);
    // Elbow/knee targets come from the physics nodes when present
    // (nodes 11/12 are the elbows); IK poles handle the bend direction.
    T.set('foreArmL', N[11] ? N[11].pos.clone() : elbow(T.get('upperArmL')!, N[4].pos, -1));
    T.set('foreArmR', N[12] ? N[12].pos.clone() : elbow(T.get('upperArmR')!, N[6].pos, 1));
    T.set('handL', N[4].pos.clone());
    T.set('handR', N[6].pos.clone());
    T.set('thighL', socketAt('thighL', pelvis));
    T.set('thighR', socketAt('thighR', pelvis));
    T.set('shinL', N[7].pos.clone());
    T.set('shinR', N[9].pos.clone());
    T.set('footL', N[8].pos.clone());
    T.set('footR', N[10].pos.clone());

    // Standing life: walk swing + idle breathing (not while bailed)
    if (!rag.isBailed) {
      const speed = Math.hypot(rag.characterVel.x, rag.characterVel.z);
      this.walkPhase += dt * (2 + speed * 1.35);
      const swing = Math.min(1, speed / 6) * 0.22;
      const sw = Math.sin(this.walkPhase) * swing;
      T.get('footL')!.addScaledVector(fwd, sw);
      T.get('footR')!.addScaledVector(fwd, -sw);
      T.get('handL')!.addScaledVector(fwd, -sw * 0.6);
      T.get('handR')!.addScaledVector(fwd, sw * 0.6);
      T.get('chest')!.y += Math.sin(time * 2.1) * 0.008;
    }

    // Vault poses (parkour layer)
    if (rag.currentVault && !rag.isBailed) {
      const ph = rag.vaultPhase;
      const lift = Math.sin(ph * Math.PI);
      if (rag.currentVault === 'kong') {
        T.set('handL', at(0.15, -0.25, 0.38)); T.set('handR', at(0.15, 0.25, 0.38));
        T.set('footL', at(-0.25, -0.15, 0.3)); T.set('footR', at(-0.25, 0.15, 0.3));
      } else if (rag.currentVault === 'dash') {
        T.set('footL', at(-0.3, -0.12, 0.55)); T.set('footR', at(-0.3, 0.12, 0.55));
        T.set('handL', at(0.2, -0.3, -0.1)); T.set('handR', at(0.2, 0.3, -0.1));
      } else { // lazy
        T.set('footL', at(-0.3, -0.45, 0.2)); T.set('footR', at(-0.45, -0.3, -0.1));
        T.set('handL', at(0.1, -0.3, 0.3));
      }
      T.get('pelvis')!.y += lift * 0.1;
    }


    // BIKES riding pose: hands locked to the grips, feet on the pedals
    // (crank-driven), pelvis on the seat — standing over the pedals when
    // hopping / pedaling hard / airborne. Targets come from the bike's
    // own frame so the body and the bike never disagree.
    const bikeDesired = new Map<string, THREE.Vector3>();
    if (rag.vehicle === 'bmx' && !rag.isBailed) {
      const f = rag.bike.frame(rag.characterPos, rag.characterHeading);
      const stand = rag.bike.standing;
      const pelvisT = f.seat.clone()
        .lerp(f.bb.clone().add(new THREE.Vector3(0, 0.62, 0.02)), stand);
      pelvisT.y += 0.10;
      T.set('pelvis', pelvisT);
      T.set('spine', pelvisT.clone().lerp(chest, 0.45));
      // Chest/head lean over the bars, more when standing
      const leanF = 0.18 + stand * 0.14;
      T.set('chest', pelvisT.clone().addScaledVector(fwd, leanF).add(new THREE.Vector3(0, 0.42, 0)));
      T.set('head', T.get('chest')!.clone().addScaledVector(fwd, 0.08).add(new THREE.Vector3(0, 0.34, 0)));
      T.set('neck', T.get('chest')!.clone().lerp(T.get('head')!, 0.55));
      T.set('upperArmL', socketAt('upperArmL', T.get('chest')!));
      T.set('upperArmR', socketAt('upperArmR', T.get('chest')!));
      bikeDesired.set('handL', f.gripL);
      bikeDesired.set('handR', f.gripR);
      bikeDesired.set('footL', f.pedalL.clone().add(new THREE.Vector3(0, 0.03, 0)));
      bikeDesired.set('footR', f.pedalR.clone().add(new THREE.Vector3(0, 0.03, 0)));
      // Knees track between pelvis and pedals, pushed outboard
      T.set('shinL', pelvisT.clone().lerp(f.pedalL, 0.55).addScaledVector(side, -0.07).add(new THREE.Vector3(0, 0.05, 0)));
      T.set('shinR', pelvisT.clone().lerp(f.pedalR, 0.55).addScaledVector(side, 0.07).add(new THREE.Vector3(0, 0.05, 0)));
      T.set('thighL', socketAt('thighL', pelvisT));
      T.set('thighR', socketAt('thighR', pelvisT));
      // Air grabs: one hand leaves the bars
      if (rag.bike.grab === 'one_hand') bikeDesired.set('handR', T.get('head')!.clone().addScaledVector(side, 0.38).add(new THREE.Vector3(0, 0.28, 0)));
      if (rag.bike.grab === 'seat_grab') bikeDesired.set('handR', f.seat.clone().addScaledVector(side, 0.09).add(new THREE.Vector3(0, 0.06, 0)));
      if (rag.bike.grab === 'tire_grab') bikeDesired.set('handR', f.rearTire.clone().addScaledVector(side, 0.11).add(new THREE.Vector3(0, 0.14, 0)));
    }

    // Pose shaping (bail poses) — eased targets so mid-fall switches blend
    const desired = new Map<string, THREE.Vector3>();
    if (rag.isBailed && pose !== 'none') {
      const P = (k: string, v: THREE.Vector3) => desired.set(k, v);
      switch (pose) {
        case 'spread_eagle':
          P('handL', at(0.55, -1.05, 0)); P('handR', at(0.55, 1.05, 0));
          P('footL', at(-0.95, -0.55, 0)); P('footR', at(-0.95, 0.55, 0)); break;
        case 'starfish':
          P('handL', at(0.9, -1.0, 0)); P('handR', at(0.9, 1.0, 0));
          P('footL', at(-0.95, -0.7, 0)); P('footR', at(-0.95, 0.7, 0)); break;
        case 'cannonball':
          P('handL', N[7].pos.clone()); P('handR', N[9].pos.clone());
          P('footL', at(-0.35, -0.16, 0.1)); P('footR', at(-0.35, 0.16, 0.1)); break;
        case 'tuck':
          P('handL', N[8].pos.clone()); P('handR', N[10].pos.clone());
          P('footL', at(-0.3, -0.15, 0.12)); P('footR', at(-0.3, 0.15, 0.12)); break;
        case 'praying_mantis':
          P('handL', at(0.35, -0.1, 0.22, chest)); P('handR', at(0.35, 0.1, 0.22, chest));
          P('footL', at(-0.3, -0.2, 0.15)); P('footR', at(-0.3, 0.2, 0.15)); break;
        case 'torpedo':
          P('handL', at(0.5, -0.07, 0, head)); P('handR', at(0.5, 0.07, 0, head));
          P('footL', at(-1.0, -0.09, 0)); P('footR', at(-1.0, 0.09, 0)); break;
        case 'superman':
          P('handL', at(0.35, -0.2, 0.55, head)); P('handR', at(0.35, 0.2, 0.55, head));
          P('footL', at(-1.0, -0.1, -0.05)); P('footR', at(-1.0, 0.1, -0.05)); break;
        case 'coffin':
          P('handL', at(0.3, 0.1, 0.2, chest)); P('handR', at(0.3, -0.1, 0.2, chest));
          P('footL', at(-1.0, -0.09, 0)); P('footR', at(-1.0, 0.09, 0)); break;
        case 'judo_kick':
          P('footR', at(-0.15, 0.15, 0.85)); P('footL', at(-0.7, -0.2, -0.3));
          P('handL', at(0.3, -0.3, 0.3, chest)); P('handR', at(0.3, 0.3, 0.3, chest)); break;
        case 'scarecrow':
          P('handL', at(0.4, -0.85, 0)); P('handR', at(0.4, 0.85, 0));
          P('footR', at(-0.3, 0.2, 0.3)); P('footL', at(-0.95, -0.15, 0)); break;
        case 'back_scratcher':
          P('handR', at(0.18, 0.1, -0.28, head)); P('handL', at(-0.2, -0.5, 0));
          P('footL', at(-0.95, -0.2, 0)); P('footR', at(-0.95, 0.25, 0)); break;
        case 'daffy':
          P('footL', at(-0.5, -0.1, 0.8)); P('footR', at(-0.5, 0.1, -0.8));
          P('handL', at(0.3, -0.8, 0)); P('handR', at(0.3, 0.8, 0)); break;
        case 'layout':
          P('handL', at(0.35, -0.75, -0.25)); P('handR', at(0.35, 0.75, -0.25));
          P('footL', at(-1.0, -0.09, -0.05)); P('footR', at(-1.0, 0.09, -0.05));
          P('head', at(0.05, 0, -0.14, head)); break;
        case 'flying_squirrel':
          P('handL', at(0.1, -0.9, 0)); P('handR', at(0.1, 0.9, 0));
          P('footL', at(-0.9, -0.5, 0)); P('footR', at(-0.9, 0.5, 0)); break;
        case 'meat_hook':
          P('handR', at(0.45, 0.15, 0, head)); P('handL', at(-0.3, -0.4, 0));
          P('footR', at(-0.4, 0.2, 0.25)); break;
      }
    }

    // Skate grabs — hands to the board (feet midpoint), knees up on Method
    if (grab !== 'none' && rag.vehicle === 'skateboard') {
      const board = N[8].pos.clone().add(N[10].pos).multiplyScalar(0.5);
      const g = (k: string, su: number, ss: number, sf: number) =>
        desired.set(k, board.clone().addScaledVector(up, su).addScaledVector(side, ss).addScaledVector(fwd, sf));
      switch (grab) {
        case 'indy': g('handR', 0.12, 0.16, 0); break;
        case 'melon': g('handL', 0.12, -0.16, 0); break;
        case 'stalefish': g('handR', 0.12, 0.1, -0.35); break;
        case 'tail_grab': g('handR', 0.1, 0, -0.48); break;
        case 'nose_grab': g('handL', 0.1, 0, 0.48); break;
        case 'method':
          g('handL', 0.12, -0.16, 0);
          desired.set('footL', at(-0.35, -0.16, 0.1)); desired.set('footR', at(-0.35, 0.16, 0.1));
          break;
      }
    }

    // Taunt (standing): both hands up, little bounce
    if (this.tauntTimer > 0) {
      this.tauntTimer -= dt;
      if (!rag.isBailed) {
        desired.set('handL', at(0.55, -0.28, 0.1, head));
        desired.set('handR', at(0.55, 0.28, 0.1, head));
        T.get('pelvis')!.y += Math.abs(Math.sin(this.tauntTimer * 10)) * 0.04;
      }
    }

    bikeDesired.forEach((v, k) => desired.set(k, v));

    // Ease shaped targets (this is the pose blending)
    const keyToRole: Record<string, Role> = { handL: 'handL', handR: 'handR', footL: 'footL', footR: 'footR', head: 'head' };
    Object.keys(keyToRole).forEach(k => {
      const role = keyToRole[k];
      const want = desired.get(k);
      const cur = this.shaped.get(k) ?? T.get(role)!.clone();
      if (want) {
        cur.lerp(want, 1 - Math.exp(-9 * dt));
        this.shaped.set(k, cur);
        T.set(role, cur.clone());
      } else if (this.shaped.has(k)) {
        cur.lerp(T.get(role)!, 1 - Math.exp(-9 * dt));
        this.shaped.set(k, cur);
        T.set(role, cur.clone());
        if (cur.distanceTo(T.get(role)!) < 0.02) this.shaped.delete(k);
      }
    });
    // Elbows/knees follow shaped hands/feet part-way so limbs bend naturally
    T.set('foreArmL', elbow(T.get('upperArmL')!, T.get('handL')!, -1));
    T.set('foreArmR', elbow(T.get('upperArmR')!, T.get('handR')!, 1));
    T.set('shinL', T.get('shinL')!.clone().lerp(T.get('footL')!, 0.0)); // knees stay on physics nodes

    // --- Solve: ROTATION-ONLY driving (the anti-stretch fix) ---
    // Only socket roots (pelvis/shoulders/hips, parented to the armature
    // on these rigs) are positioned. Every descendant bone keeps its rest
    // local position exactly and is only ROTATED — aimed by analytic
    // two-bone IK using the model's true rest lengths, with end targets
    // clamped to reach. The mesh therefore cannot stretch: proportions
    // are the source model's, always.
    const tmpQ = new THREE.Quaternion();
    const tmpQ2 = new THREE.Quaternion();
    const worldPos = (b: THREE.Bone) => { const v = new THREE.Vector3(); b.getWorldPosition(v); return v; };
    const setWorldPos = (b: THREE.Bone, target: THREE.Vector3) => {
      if (b.parent) {
        b.parent.updateWorldMatrix(true, false);
        b.position.copy(b.parent.worldToLocal(target.clone()));
      } else b.position.copy(target);
      b.updateWorldMatrix(false, false);
    };
    const setWorldQuat = (b: THREE.Bone, worldQ: THREE.Quaternion) => {
      if (b.parent) {
        b.parent.updateWorldMatrix(true, false);
        b.parent.getWorldQuaternion(tmpQ2);
        b.quaternion.copy(tmpQ2.invert().multiply(worldQ));
      } else b.quaternion.copy(worldQ);
      b.updateWorldMatrix(false, false);
    };
    // Rotate a bone so its rest direction points at a world target,
    // preserving its rest twist (no candy-wrapper, no position change).
    const aimBone = (role: Role, target: THREE.Vector3) => {
      const bone = this.bones.get(role);
      const restDir = this.restDir.get(bone!);
      const restQ = this.restWorldQuat.get(bone!);
      if (!bone || !restDir || !restQ) return;
      const dir = target.clone().sub(worldPos(bone));
      if (dir.lengthSq() < 0.000001) return;
      dir.normalize();
      tmpQ.setFromUnitVectors(restDir, dir);
      setWorldQuat(bone, tmpQ.multiply(restQ));
    };
    // Analytic two-bone IK: returns the mid-joint (elbow/knee) position.
    const ikMid = (root: THREE.Vector3, target: THREE.Vector3, l1: number, l2: number, pole: THREE.Vector3) => {
      const toT = target.clone().sub(root);
      let d = toT.length();
      const maxD = Math.max(0.01, l1 + l2 - 0.001);
      const minD = Math.abs(l1 - l2) + 0.01;
      d = THREE.MathUtils.clamp(d, minD, maxD);
      const axis = toT.lengthSq() > 0.000001 ? toT.normalize() : pole.clone();
      const clampedTarget = root.clone().addScaledVector(axis, d);
      const cosA = THREE.MathUtils.clamp((l1 * l1 + d * d - l2 * l2) / (2 * l1 * d), -1, 1);
      const along = l1 * cosA;
      const h = Math.sqrt(Math.max(0, l1 * l1 - along * along));
      let poleDir = pole.clone().addScaledVector(axis, -pole.dot(axis));
      if (poleDir.lengthSq() < 0.0001) poleDir = new THREE.Vector3(0, -1, 0).addScaledVector(axis, axis.y);
      poleDir.normalize();
      return {
        mid: root.clone().addScaledVector(axis, along).addScaledVector(poleDir, h),
        end: clampedTarget,
      };
    };
    const lenOf = (a: Role, b: Role, fallback: number) => this.boneLen.get(a + '>' + b) ?? fallback;

    // 1) Pelvis root: position + torso orientation
    const pelvisBone = this.bones.get('pelvis')!;
    setWorldPos(pelvisBone, T.get('pelvis')!);
    const restPelvisQ = this.restWorldQuat.get(pelvisBone);
    if (restPelvisQ) setWorldQuat(pelvisBone, basisDelta.clone().multiply(restPelvisQ));

    // 2) Spine chain: rotation-only aims up the torso
    if (this.bones.has('spine')) aimBone('spine', T.get('chest')!);
    aimBone('chest', T.get('neck') ?? T.get('head')!);
    if (this.bones.has('neck')) aimBone('neck', T.get('head')!);
    // Head orientation follows the torso frame (looks where the body faces,
    // tilts with pose head targets) instead of flopping on the neck aim.
    const headBone = this.bones.get('head')!;
    const restHeadQ = this.restWorldQuat.get(headBone);
    if (restHeadQ) setWorldQuat(headBone, basisDelta.clone().multiply(restHeadQ));

    // 3) Arms: position shoulder socket, IK elbow (pole: back+down), aim
    const solveArm = (upper: Role, fore: Role, hand: Role, sgn: number) => {
      const upperBone = this.bones.get(upper)!;
      // Socket is carried by the repaired hierarchy (clavicle/chest) —
      // never teleported; teleporting tore the clavicle mesh.
      const root = worldPos(upperBone);
      const pole = fwd.clone().multiplyScalar(-1).addScaledVector(up, -0.35).addScaledVector(side, sgn * 0.25);
      // Blend pole toward the physics elbow so tumbles bend naturally
      const physElbow = T.get(fore);
      if (physElbow && rag.isBailed) pole.add(physElbow.clone().sub(root).multiplyScalar(0.6));
      const { mid, end } = ikMid(root, T.get(hand)!, lenOf(upper, fore, 0.28), lenOf(fore, hand, 0.26), pole);
      aimBone(upper, mid);
      aimBone(fore, end);
    };
    solveArm('upperArmL', 'foreArmL', 'handL', -1);
    solveArm('upperArmR', 'foreArmR', 'handR', 1);

    // 4) Legs: position hip socket, IK knee (pole: forward), aim, foot flat
    const solveLeg = (thigh: Role, shin: Role, foot: Role, sgn: number) => {
      const thighBone = this.bones.get(thigh)!;
      // Hip socket carried by pelvis through repaired hierarchy.
      const root = worldPos(thighBone);
      const pole = fwd.clone().addScaledVector(side, sgn * 0.12);
      const physKnee = T.get(shin);
      if (physKnee && rag.isBailed) pole.add(physKnee.clone().sub(root).multiplyScalar(0.6));
      const { mid, end } = ikMid(root, T.get(foot)!, lenOf(thigh, shin, 0.42), lenOf(shin, foot, 0.42), pole);
      aimBone(thigh, mid);
      aimBone(shin, end);
      // Foot orientation: flat to the torso frame when standing/riding so
      // feet plant on board/pedals/ground instead of dangling at rest angle
      if (!rag.isBailed) {
        const footBone = this.bones.get(foot);
        const restFootQ = footBone ? this.restWorldQuat.get(footBone) : undefined;
        if (footBone && restFootQ) {
          const flatQ = new THREE.Quaternion().setFromRotationMatrix(
            new THREE.Matrix4().makeBasis(
              new THREE.Vector3(side.x, 0, side.z).normalize(),
              new THREE.Vector3(0, 1, 0),
              new THREE.Vector3(-fwd.x, 0, -fwd.z).normalize()));
          const restFlat = this.restBasisQ.clone();
          setWorldQuat(footBone, flatQ.multiply(restFlat.invert()).multiply(restFootQ));
        }
      }
    };
    solveLeg('thighL', 'shinL', 'footL', -1);
    solveLeg('thighR', 'shinR', 'footR', 1);

    this.group.updateMatrixWorld(true);
  }
}
