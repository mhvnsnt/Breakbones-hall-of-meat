/**
 * Vehicle crash / occupant injury — soft-body node/beam chassis
 * (src/skate-bases/softbody.mjs, Rigs of Rods system shape) feeding the
 * Hall of Meat hospital bill. Muse Fringe, Jan 1 2027.
 */
import { createChassis, stepSoftBody, occupantInjury, ejectionCheck } from '../skate-bases/softbody.mjs';
import { INITIAL_BONES } from '../physics/ragdoll';
export interface CrashResult { peakG: number; ejected: boolean; brokenBones: string[]; bill: number; brokenBeams: number; maxStrain: number; }
/** Simulate a frontal crash: chassis at speedMps into a wall (front nodes stop). */
export function simulateCrash(speedMps: number, belted = false, seconds = 1.2): CrashResult {
  const sb = createChassis({ occupant: true });
  sb.nodes.forEach((n: any) => { n.pos[1] += 0.35; n.vel = [0, 0, -speedMps]; });
  let peakG = 0, prevVy = 0; const occ = sb.nodes[8];
  for (let t = 0; t < seconds; t += 1 / 60) {
    // Wall at z=-2.6: clamp chassis nodes, occupant keeps momentum unless belted beams hold.
    stepSoftBody(sb, 1 / 60);
    for (let i = 0; i < 8; i++) { const n = sb.nodes[i];
      if (n.pos[2] < -2.6) { const dv = Math.abs(n.vel[2]); peakG = Math.max(peakG, dv / (1 / 60) / 9.81 * 0.12);
        n.pos[2] = -2.6; n.vel[2] = Math.max(0, n.vel[2]); } }
    peakG = Math.max(peakG, Math.abs(occ.vel[1] - prevVy) / (1 / 60) / 9.81 * 0.05); prevVy = occ.vel[1];
  }
  const ejected = ejectionCheck({ deltaV: speedMps, belted });
  const inj = occupantInjury({ peakG: Math.max(peakG, speedMps * 1.1), ejected, belted, bones: INITIAL_BONES });
  return { peakG: inj.peakG, ejected, brokenBones: inj.brokenBones, bill: inj.bill,
    brokenBeams: sb.brokenBeams, maxStrain: sb.maxStrain };
}
