export type VehicleType = 'foot' | 'skateboard' | 'bmx' | 'cart' | 'pogo' | 'unicycle'; // Wave 2: pogo + unicycle modes (Muse Fringe)

/** The four playable modes. Bikes unlocked 2026-12-12 (boss order: build now, own physics). */
export type GameMode = 'skateboard' | 'foot' | 'vehicle' | 'bikes' | 'pogo' | 'unicycle';

/** Bike air grabs — one hand off / hand to seat / hand to tire. */
export type BikeGrabType = 'none' | 'one_hand' | 'seat_grab' | 'tire_grab';

export type RagdollPose =
  | 'none'
  | 'cannonball'
  | 'spread_eagle'
  | 'torpedo'
  | 'judo_kick'
  | 'flying_squirrel'
  | 'meat_hook'
  | 'coffin'
  | 'superman'
  | 'starfish'
  | 'tuck'
  | 'scarecrow'
  | 'back_scratcher'
  | 'daffy'
  | 'praying_mantis'
  | 'layout';

/** Skate grabs — arm-pose presets while on/near the board. */
export type GrabType =
  | 'none'
  | 'indy'
  | 'melon'
  | 'method'
  | 'stalefish'
  | 'tail_grab'
  | 'nose_grab';

export type FlipType = 'frontflip' | 'backflip' | 'sideflip' | 'barrel_roll' | 'cork';

export type VaultType = 'kong' | 'dash' | 'lazy';

export interface BoneState {
  id: string;
  name: string;
  category: 'head' | 'torso' | 'arms' | 'legs';
  isBroken: boolean;
  fractureType: 'none' | 'hairline' | 'fracture' | 'compound' | 'shattered';
  damage: number; // 0 to 100
  cost: number;
  breakImpulse: number;
}

export interface StuntStats {
  score: number;
  hospitalBill: number;
  brokenBonesCount: number;
  maxAirTime: number;
  currentAirTime: number;
  maxSpeed: number;
  currentSpeed: number;
  fallDistance: number;
  multiplier: number;
  rotations: number;
  crackedBonesList: string[];
}

export interface ImpactEvent {
  id: number;
  boneName: string;
  force: number;
  bill: number;
  position: [number, number, number];
  timestamp: number;
}

export interface StuntSpot {
  id: string;
  name: string;
  tagline: string;
  difficulty: 'Easy' | 'Medium' | 'Extreme' | 'Insane';
  heightMeters: number;
  spawnPosition: [number, number, number];
  spawnRotation: number;
  description: string;
}

export interface Challenge {
  id: string;
  title: string;
  description: string;
  targetBill: number;
  targetBones: number;
  targetAirtime: number;
  completed: boolean;
  rewardPoints: number;
}
