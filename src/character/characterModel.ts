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
  { id: 'baker', name: 'Day of the Dead Baker', team: 'League Model', file: 'models/baker.glb', note: '0.3 MB · Mixamo rig · light + fast' },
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

const norm = (n: string) => n.toLowerCase().replace(/^mixamorig:/, '').replace(/[^a-z0-9_]/g, '');

export class CharacterModel {
  public group: THREE.Group = new THREE.Group();
  public ready = false;
  public failed = false;

  private bones = new Map<Role, THREE.Bone>();
  private order: THREE.Bone[] = [];
  private aimChild = new Map<THREE.Bone, THREE.Bone>();
  private restWorldQuat = new Map<THREE.Bone, THREE.Quaternion>();
  private restDir = new Map<THREE.Bone, THREE.Vector3>();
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

      // Scale so the model's head sits at the ragdoll's head height (~1.75 m)
      this.group.updateMatrixWorld(true);
      const headPos = new THREE.Vector3();
      this.bones.get('head')!.getWorldPosition(headPos);
      const s = headPos.y > 0.2 ? 1.75 / headPos.y : 1;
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

      // Shadows on the real model
      gltf.scene.traverse(o => {
        const m = o as THREE.Mesh;
        if (m.isMesh || (m as unknown as THREE.SkinnedMesh).isSkinnedMesh) { m.castShadow = true; m.receiveShadow = false; }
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

    // Torso frame
    const up = chest.clone().sub(pelvis).normalize();
    const fwdGuess = new THREE.Vector3(-Math.sin(rag.characterHeading), 0, -Math.cos(rag.characterHeading));
    let side = new THREE.Vector3().crossVectors(up, fwdGuess);
    if (side.lengthSq() < 0.01) side.set(1, 0, 0); else side.normalize();
    const fwd = new THREE.Vector3().crossVectors(side, up).normalize();
    const at = (su: number, ss: number, sf: number, base: THREE.Vector3 = pelvis) =>
      base.clone().addScaledVector(up, su).addScaledVector(side, ss).addScaledVector(fwd, sf);

    // Base targets straight from the physics nodes
    const T = new Map<Role, THREE.Vector3>();
    T.set('pelvis', pelvis.clone());
    T.set('spine', pelvis.clone().lerp(chest, 0.45));
    T.set('chest', chest.clone());
    T.set('neck', chest.clone().lerp(head, 0.55));
    T.set('head', head.clone());
    T.set('upperArmL', N[3].pos.clone());
    T.set('upperArmR', N[5].pos.clone());
    const elbow = (sh: THREE.Vector3, ha: THREE.Vector3, sgn: number) =>
      sh.clone().lerp(ha, 0.5).addScaledVector(side, sgn * 0.07).addScaledVector(fwd, -0.09);
    T.set('foreArmL', elbow(N[3].pos, N[4].pos, -1));
    T.set('foreArmR', elbow(N[5].pos, N[6].pos, 1));
    T.set('handL', N[4].pos.clone());
    T.set('handR', N[6].pos.clone());
    T.set('thighL', pelvis.clone().lerp(N[7].pos, 0.15));
    T.set('thighR', pelvis.clone().lerp(N[9].pos, 0.15));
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
      T.set('upperArmL', T.get('chest')!.clone().addScaledVector(side, -0.2));
      T.set('upperArmR', T.get('chest')!.clone().addScaledVector(side, 0.2));
      bikeDesired.set('handL', f.gripL);
      bikeDesired.set('handR', f.gripR);
      bikeDesired.set('footL', f.pedalL.clone().add(new THREE.Vector3(0, 0.03, 0)));
      bikeDesired.set('footR', f.pedalR.clone().add(new THREE.Vector3(0, 0.03, 0)));
      // Knees track between pelvis and pedals, pushed outboard
      T.set('shinL', pelvisT.clone().lerp(f.pedalL, 0.55).addScaledVector(side, -0.07).add(new THREE.Vector3(0, 0.05, 0)));
      T.set('shinR', pelvisT.clone().lerp(f.pedalR, 0.55).addScaledVector(side, 0.07).add(new THREE.Vector3(0, 0.05, 0)));
      T.set('thighL', pelvisT.clone().lerp(T.get('shinL')!, 0.15));
      T.set('thighR', pelvisT.clone().lerp(T.get('shinR')!, 0.15));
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

    // --- Solve: position bones parent-first, aim each at its child target ---
    const tmpV = new THREE.Vector3();
    const tmpQ = new THREE.Quaternion();
    const tmpQ2 = new THREE.Quaternion();
    for (const bone of this.order) {
      const role = [...this.bones.entries()].find(([, b]) => b === bone)?.[0] as Role | undefined;
      if (!role) continue;
      const target = T.get(role);
      if (!target) continue;
      bone.parent?.updateWorldMatrix(true, false);
      // Position
      if (bone.parent) {
        tmpV.copy(target);
        bone.parent.worldToLocal(tmpV);
        bone.position.copy(tmpV);
      } else {
        bone.position.copy(target);
      }
      bone.updateWorldMatrix(false, false);
      // Aim at child
      const child = this.aimChild.get(bone);
      const restDir = this.restDir.get(bone);
      const restQ = this.restWorldQuat.get(bone);
      if (child && restDir && restQ) {
        const childRole = [...this.bones.entries()].find(([, b]) => b === child)?.[0] as Role | undefined;
        const childTarget = childRole ? T.get(childRole) : undefined;
        if (childTarget) {
          const boneWorld = new THREE.Vector3();
          bone.getWorldPosition(boneWorld);
          const dir = childTarget.clone().sub(boneWorld);
          if (dir.lengthSq() > 0.0001) {
            dir.normalize();
            tmpQ.setFromUnitVectors(restDir, dir);
            const worldQ = tmpQ.multiply(restQ);
            if (bone.parent) {
              bone.parent.getWorldQuaternion(tmpQ2);
              bone.quaternion.copy(tmpQ2.invert().multiply(worldQ));
            } else {
              bone.quaternion.copy(worldQ);
            }
          }
        }
      }
    }
    this.group.updateMatrixWorld(true);
  }
}
