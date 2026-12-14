/**
 * HALL OF MEAT scoring — Skate 2/3 design reimplemented in our own code
 * (boss order 2026-12-14, skate-mod layer; no extracted files).
 *
 * Four buckets, exactly like the reference design:
 *   POINTS      — airtime, speed, rotations and flight distance while bailed
 *   BODY DAMAGE — the hospital bill, converted to points
 *   STYLE       — poses held long enough to register, gestures, and holding
 *                 a registered pose through a bone break
 *   OBJECTS     — destructibles smashed on the way down
 * A multiplier grows with breaks / registered poses / smashed objects and
 * applies to the bucket sum.
 *
 * KEEP-FALLING COMBO: the first ground contact starts a 5 s window. New
 * breaks, object breaks, pose registrations and push-offs refresh it to
 * full; sliding fast on the ground trickle-refreshes it (net drain, capped
 * at full). The card closes when the window has expired AND the body has
 * slowed below 1.5 m/s, or 2.5 s after expiry no matter what. A refresh
 * after expiry but before close revives the combo — that is the whole
 * keep-falling game.
 *
 * This module is pure (no Three.js, no React): the parent feeds it one
 * update per frame from the ragdoll and reads snapshots for the card.
 * MEAT constants are exported so the FiveM data layer can mirror them.
 */

export interface MeatBuckets {
  points: number;
  bodyDamage: number;
  style: number;
  objects: number;
}

export interface MeatSnapshot {
  active: boolean;
  closed: boolean;
  buckets: MeatBuckets;
  total: number;
  bill: number;
  multiplier: number;
  comboLeft: number;
  comboMax: number;
  poseName: string;
  poseProgress: number;
  registeredPoses: string[];
  gestureName: string;
  flash: { text: string; n: number } | null;
  brokenCount: number;
}

export interface MeatUpdateInput {
  bailed: boolean;
  airborne: boolean;
  contact: boolean;
  speed: number;
  bill: number;
  brokenCount: number;
  pose: string;
  rotations: number;
  flightDist: number;
}

/** Gesture cycle order (HUD RT while bailed). */
export const MEAT_GESTURES = ['shaka', 'horns', 'wave', 'point', 'fist_pump'] as const;

export const MEAT = {
  /** Keep-falling window, seconds. Starts on first ground contact. */
  comboWindow: 5,
  /** Seconds a pose must be held (while bailed) to register. */
  poseHoldSeconds: 0.8,
  /** Style points per registered pose (once per pose per bail). */
  posePoints: 1500,
  /** Style points per gesture (first time per gesture per bail). */
  gesturePoints: 750,
  /** Style bonus when a bone breaks while holding a registered pose. */
  poseThroughBreakBonus: 2500,
  /** Objects bucket points when addObjectBreak is called without points. */
  objectPoints: 1000,
  /** POINTS bucket rates. */
  airtimePointsPerSec: 400,
  speedPointsPerSecPerSpeed: 25, // x speed (m/s), per second bailed
  rotationPoints: 2000,           // per full rotation
  flightPointsPerMeter: 120,      // per metre of new flight distance
  /** BODY DAMAGE bucket = hospital bill x this. */
  billToBodyDamage: 0.1,
  /** Multiplier growth. */
  multiplierPerBreak: 0.25,
  multiplierPerPose: 0.25,
  multiplierPerObject: 0.1,
  multiplierMax: 5,
  /** Combo trickle while sliding fast on the ground (contact, speed > 4):
   *  comboLeft gains this fraction of dt back, so the net drain is
   *  (1 - rate) and the bar is capped at comboWindow. */
  comboTrickleRate: 0.6,
  comboTrickleSpeed: 4,
  /** Card closes after expiry once speed drops below this... */
  comboCloseSpeed: 1.5,
  /** ...or this many seconds after expiry, regardless of speed. */
  comboCloseGraceSeconds: 2.5,
  /** How long each flash banner stays up. */
  flashSeconds: 1.1,
} as const;

const pretty = (id: string) => id.replace(/_/g, ' ').toUpperCase();

export class MeatScoring {
  private active = false;
  private closed = false;
  /** After a close, seeing bailed=false re-arms auto-start for the next bail
   *  (so a forgotten reset() between bails cannot wedge the card shut). */
  private rearmed = false;

  private points = 0;
  private style = 0;
  private objects = 0;
  private objectsBroken = 0;
  private bill = 0;
  private brokenCount = 0;

  private registeredPoses: string[] = [];
  private gesturesDone = new Set<string>();
  private gestureName = 'none';
  private poseName = 'none';
  private poseHoldPose = 'none';
  private poseHoldTime = 0;

  private comboStarted = false;
  private comboLeft = 0;
  private expiredFor = 0;

  private prevBill = 0;
  private prevBroken = 0;
  private maxRotations = 0;
  private maxFlightDist = 0;

  private flashQueue: string[] = [];
  private flashCurrent: { text: string; n: number } | null = null;
  private flashTimer = 0;
  private flashSeq = 0;

  /** Gestures / object breaks that arrive before the first bailed update
   *  (same frame as the bail) are banked and applied on activation. */
  private pendingGestures: string[] = [];
  private pendingObjects: { label: string; points?: number }[] = [];

  reset(): void {
    this.active = false;
    this.closed = false;
    this.rearmed = false;
    this.points = 0;
    this.style = 0;
    this.objects = 0;
    this.objectsBroken = 0;
    this.bill = 0;
    this.brokenCount = 0;
    this.registeredPoses = [];
    this.gesturesDone.clear();
    this.gestureName = 'none';
    this.poseName = 'none';
    this.poseHoldPose = 'none';
    this.poseHoldTime = 0;
    this.comboStarted = false;
    this.comboLeft = 0;
    this.expiredFor = 0;
    this.prevBill = 0;
    this.prevBroken = 0;
    this.maxRotations = 0;
    this.maxFlightDist = 0;
    this.flashQueue = [];
    this.flashCurrent = null;
    this.flashTimer = 0;
    this.pendingGestures = [];
    this.pendingObjects = [];
  }

  /** Style points the first time each gesture is thrown in a bail. */
  addGesture(name: string): void {
    if (!name || name === 'none') return;
    this.gestureName = name;
    if (!this.active) {
      if (!this.closed) this.pendingGestures.push(name);
      return;
    }
    if (this.gesturesDone.has(name)) return; // repeat: no farm, no flash
    this.gesturesDone.add(name);
    this.style += MEAT.gesturePoints;
    this.pushFlash(pretty(name));
  }

  /** Objects bucket + combo refresh. */
  addObjectBreak(label: string, points?: number): void {
    if (!this.active) {
      if (!this.closed) this.pendingObjects.push({ label, points });
      return;
    }
    this.objects += points ?? MEAT.objectPoints;
    this.objectsBroken++;
    this.pushFlash(pretty(label));
    this.refreshCombo();
  }

  /** Push-off (and any other keep-falling event) refreshes the window.
   *  No-op before first ground contact: the window cannot start in the air. */
  refreshCombo(): void {
    if (!this.active || this.closed || !this.comboStarted) return;
    this.comboLeft = MEAT.comboWindow;
    this.expiredFor = 0;
  }

  update(dt: number, s: MeatUpdateInput): MeatSnapshot {
    const step = Math.max(0, Math.min(dt, 0.1));

    if (!s.bailed) {
      if (this.active) this.close();       // got up / respawned mid-card
      else if (this.closed) this.rearmed = true;
      return this.snapshot();
    }

    if (!this.active) {
      if (this.closed && !this.rearmed) return this.snapshot(); // still the same bail
      this.activate(s);
    }

    // --- POINTS bucket -------------------------------------------------
    if (s.airborne) this.points += MEAT.airtimePointsPerSec * step;
    this.points += Math.max(0, s.speed) * MEAT.speedPointsPerSecPerSpeed * step;
    if (s.rotations > this.maxRotations) {
      this.points += (s.rotations - this.maxRotations) * MEAT.rotationPoints;
      this.maxRotations = s.rotations;
    }
    if (s.flightDist > this.maxFlightDist) {
      this.points += (s.flightDist - this.maxFlightDist) * MEAT.flightPointsPerMeter;
      this.maxFlightDist = s.flightDist;
    }

    // --- BODY DAMAGE bucket (derived from bill) + break events ---------
    this.bill = Math.max(0, s.bill);
    this.brokenCount = Math.max(0, s.brokenCount);
    const billJumped = this.bill > this.prevBill;
    const newBreaks = this.brokenCount - this.prevBroken;
    if (billJumped || newBreaks > 0) {
      if (newBreaks > 0) {
        this.pushFlash(newBreaks === 1 ? 'BONE BROKEN' : `${newBreaks} BONES BROKEN`);
      }
      // Pose held through the break: currently holding a registered pose
      // when the bill jumps.
      if (billJumped && this.poseName !== 'none' && this.registeredPoses.includes(this.poseName)) {
        this.style += MEAT.poseThroughBreakBonus;
        this.pushFlash('POSE HELD THROUGH BREAK');
      }
      this.refreshCombo();
    }
    this.prevBill = this.bill;
    this.prevBroken = this.brokenCount;

    // --- STYLE bucket: pose registration -------------------------------
    this.poseName = s.pose || 'none';
    if (this.poseName === 'none') {
      this.poseHoldPose = 'none';
      this.poseHoldTime = 0;
    } else if (this.registeredPoses.includes(this.poseName)) {
      this.poseHoldPose = this.poseName;
      this.poseHoldTime = MEAT.poseHoldSeconds;
    } else {
      if (this.poseHoldPose !== this.poseName) {
        this.poseHoldPose = this.poseName;
        this.poseHoldTime = 0;
      }
      this.poseHoldTime += step;
      if (this.poseHoldTime >= MEAT.poseHoldSeconds) {
        this.registeredPoses.push(this.poseName);
        this.style += MEAT.posePoints;
        this.pushFlash(pretty(this.poseName));
        this.refreshCombo();
      }
    }

    // --- KEEP-FALLING COMBO --------------------------------------------
    if (s.contact && !this.comboStarted) {
      this.comboStarted = true;
      this.comboLeft = MEAT.comboWindow;
      this.expiredFor = 0;
    } else if (this.comboStarted) {
      this.comboLeft -= step;
      if (s.contact && s.speed > MEAT.comboTrickleSpeed) {
        this.comboLeft = Math.min(
          MEAT.comboWindow,
          this.comboLeft + step * MEAT.comboTrickleRate,
        );
      }
      if (this.comboLeft <= 0) {
        this.comboLeft = 0;
        this.expiredFor += step;
        if (s.speed < MEAT.comboCloseSpeed || this.expiredFor >= MEAT.comboCloseGraceSeconds) {
          this.close();
        }
      } else {
        this.expiredFor = 0;
      }
    }

    // --- Flash queue ----------------------------------------------------
    if (this.flashCurrent) {
      this.flashTimer -= step;
      if (this.flashTimer <= 0) {
        this.flashCurrent = null;
        this.nextFlash();
      }
    }

    return this.snapshot();
  }

  snapshot(): MeatSnapshot {
    const buckets: MeatBuckets = {
      points: Math.round(this.points),
      bodyDamage: Math.round(this.bill * MEAT.billToBodyDamage),
      style: Math.round(this.style),
      objects: Math.round(this.objects),
    };
    const multiplier = this.multiplier();
    const poseProgress = this.poseName === 'none'
      ? 0
      : this.registeredPoses.includes(this.poseName)
        ? 1
        : Math.min(1, this.poseHoldTime / MEAT.poseHoldSeconds);
    return {
      active: this.active,
      closed: this.closed,
      buckets,
      total: Math.round(
        (buckets.points + buckets.bodyDamage + buckets.style + buckets.objects) * multiplier,
      ),
      bill: Math.round(this.bill),
      multiplier,
      comboLeft: this.comboLeft,
      comboMax: MEAT.comboWindow,
      poseName: this.poseName,
      poseProgress,
      registeredPoses: [...this.registeredPoses],
      gestureName: this.gestureName,
      flash: this.flashCurrent ? { ...this.flashCurrent } : null,
      brokenCount: this.brokenCount,
    };
  }

  private multiplier(): number {
    const m = 1
      + this.brokenCount * MEAT.multiplierPerBreak
      + this.registeredPoses.length * MEAT.multiplierPerPose
      + this.objectsBroken * MEAT.multiplierPerObject;
    return Math.min(MEAT.multiplierMax, Math.round(m * 100) / 100);
  }

  private activate(s: MeatUpdateInput): void {
    const pendingGestures = this.pendingGestures;
    const pendingObjects = this.pendingObjects;
    this.reset();
    this.active = true;
    // Baselines: rotations/flight/bill earned before this bail never count.
    this.maxRotations = Math.max(0, s.rotations);
    this.maxFlightDist = Math.max(0, s.flightDist);
    this.prevBill = Math.max(0, s.bill);
    this.prevBroken = Math.max(0, s.brokenCount);
    this.bill = this.prevBill;
    this.brokenCount = this.prevBroken;
    this.poseName = s.pose || 'none';
    for (const g of pendingGestures) this.addGesture(g);
    for (const o of pendingObjects) this.addObjectBreak(o.label, o.points);
  }

  private close(): void {
    this.active = false;
    this.closed = true;
    this.comboLeft = 0;
  }

  private pushFlash(text: string): void {
    if (this.flashCurrent?.text === text) return;
    if (this.flashQueue[this.flashQueue.length - 1] === text) return;
    this.flashQueue.push(text);
    if (!this.flashCurrent) this.nextFlash();
  }

  private nextFlash(): void {
    const text = this.flashQueue.shift();
    if (text === undefined) return;
    this.flashCurrent = { text, n: ++this.flashSeq };
    this.flashTimer = MEAT.flashSeconds;
  }
}
