// Types for src/skate-bases/*.mjs (original, Muse Fringe).
export const ABIN_BONES: number;
export function parseSqtbin(buffer: any, frames: number, bones?: number): Float32Array;
export function frameWorldTransforms(floats: Float32Array, frame: number, parents: number[], bones?: number): any[];
export function validateClip(floats: Float32Array, frames: number, parents: number[], bones?: number): any;
export const EUPHORIA_BEHAVIORS: readonly string[];
export const BEHAVIOR_TENSION: Record<string, number>;
export function selectEuphoriaBehavior(s?: any): string;
export const ADVERTISING: any;
export function createSoftBody(nodes: any[], beams: any[]): any;
export function stepSoftBody(sb: any, dt: number, opts?: any): any;
export function createChassis(opts?: any): any;
export function occupantInjury(opts?: any): any;
export function ejectionCheck(opts?: any): boolean;
