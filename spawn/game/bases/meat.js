export const MEAT_GESTURES = ["shaka", "horns", "wave", "point", "fist_pump"];
export const MEAT = {
  comboWindow: 5,
  poseHoldSeconds: 0.8,
  posePoints: 1500,
  gesturePoints: 750,
  poseThroughBreakBonus: 2500,
  objectPoints: 1000,
  airtimePointsPerSec: 400,
  speedPointsPerSecPerSpeed: 25,
  rotationPoints: 2000,
  flightPointsPerMeter: 120,
  billToBodyDamage: 0.1,
  multiplierPerBreak: 0.25,
  multiplierPerPose: 0.25,
  multiplierPerObject: 0.1,
  multiplierMax: 5,
  comboTrickleRate: 0.6,
  comboTrickleSpeed: 4,
  comboCloseSpeed: 1.5,
  comboCloseGraceSeconds: 2.5,
  flashSeconds: 1.1
};
const pretty = (id) => id.replace(/_/g, " ").toUpperCase();

export class MeatScoring {
  active = false;
  closed = false;
  rearmed = false;
  points = 0;
  style = 0;
  objects = 0;
  objectsBroken = 0;
  bill = 0;
  brokenCount = 0;
  registeredPoses = [];
  gesturesDone = new Set;
  gestureName = "none";
  poseName = "none";
  poseHoldPose = "none";
  poseHoldTime = 0;
  comboStarted = false;
  comboLeft = 0;
  expiredFor = 0;
  prevBill = 0;
  prevBroken = 0;
  maxRotations = 0;
  maxFlightDist = 0;
  flashQueue = [];
  flashCurrent = null;
  flashTimer = 0;
  flashSeq = 0;
  pendingGestures = [];
  pendingObjects = [];
  reset() {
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
    this.gestureName = "none";
    this.poseName = "none";
    this.poseHoldPose = "none";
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
  addGesture(name) {
    if (!name || name === "none")
      return;
    this.gestureName = name;
    if (!this.active) {
      if (!this.closed)
        this.pendingGestures.push(name);
      return;
    }
    if (this.gesturesDone.has(name))
      return;
    this.gesturesDone.add(name);
    this.style += MEAT.gesturePoints;
    this.pushFlash(pretty(name));
  }
  addObjectBreak(label, points) {
    if (!this.active) {
      if (!this.closed)
        this.pendingObjects.push({ label, points });
      return;
    }
    this.objects += points ?? MEAT.objectPoints;
    this.objectsBroken++;
    this.pushFlash(pretty(label));
    this.refreshCombo();
  }
  refreshCombo() {
    if (!this.active || this.closed || !this.comboStarted)
      return;
    this.comboLeft = MEAT.comboWindow;
    this.expiredFor = 0;
  }
  update(dt, s) {
    const step = Math.max(0, Math.min(dt, 0.1));
    if (!s.bailed) {
      if (this.active)
        this.close();
      else if (this.closed)
        this.rearmed = true;
      return this.snapshot();
    }
    if (!this.active) {
      if (this.closed && !this.rearmed)
        return this.snapshot();
      this.activate(s);
    }
    if (s.airborne)
      this.points += MEAT.airtimePointsPerSec * step;
    this.points += Math.max(0, s.speed) * MEAT.speedPointsPerSecPerSpeed * step;
    if (s.rotations > this.maxRotations) {
      this.points += (s.rotations - this.maxRotations) * MEAT.rotationPoints;
      this.maxRotations = s.rotations;
    }
    if (s.flightDist > this.maxFlightDist) {
      this.points += (s.flightDist - this.maxFlightDist) * MEAT.flightPointsPerMeter;
      this.maxFlightDist = s.flightDist;
    }
    this.bill = Math.max(0, s.bill);
    this.brokenCount = Math.max(0, s.brokenCount);
    const billJumped = this.bill > this.prevBill;
    const newBreaks = this.brokenCount - this.prevBroken;
    if (billJumped || newBreaks > 0) {
      if (newBreaks > 0) {
        this.pushFlash(newBreaks === 1 ? "BONE BROKEN" : `${newBreaks} BONES BROKEN`);
      }
      if (billJumped && this.poseName !== "none" && this.registeredPoses.includes(this.poseName)) {
        this.style += MEAT.poseThroughBreakBonus;
        this.pushFlash("POSE HELD THROUGH BREAK");
      }
      this.refreshCombo();
    }
    this.prevBill = this.bill;
    this.prevBroken = this.brokenCount;
    this.poseName = s.pose || "none";
    if (this.poseName === "none") {
      this.poseHoldPose = "none";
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
    if (s.contact && !this.comboStarted) {
      this.comboStarted = true;
      this.comboLeft = MEAT.comboWindow;
      this.expiredFor = 0;
    } else if (this.comboStarted) {
      this.comboLeft -= step;
      if (s.contact && s.speed > MEAT.comboTrickleSpeed) {
        this.comboLeft = Math.min(MEAT.comboWindow, this.comboLeft + step * MEAT.comboTrickleRate);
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
    if (this.flashCurrent) {
      this.flashTimer -= step;
      if (this.flashTimer <= 0) {
        this.flashCurrent = null;
        this.nextFlash();
      }
    }
    return this.snapshot();
  }
  snapshot() {
    const buckets = {
      points: Math.round(this.points),
      bodyDamage: Math.round(this.bill * MEAT.billToBodyDamage),
      style: Math.round(this.style),
      objects: Math.round(this.objects)
    };
    const multiplier = this.multiplier();
    const poseProgress = this.poseName === "none" ? 0 : this.registeredPoses.includes(this.poseName) ? 1 : Math.min(1, this.poseHoldTime / MEAT.poseHoldSeconds);
    return {
      active: this.active,
      closed: this.closed,
      buckets,
      total: Math.round((buckets.points + buckets.bodyDamage + buckets.style + buckets.objects) * multiplier),
      bill: Math.round(this.bill),
      multiplier,
      comboLeft: this.comboLeft,
      comboMax: MEAT.comboWindow,
      poseName: this.poseName,
      poseProgress,
      registeredPoses: [...this.registeredPoses],
      gestureName: this.gestureName,
      flash: this.flashCurrent ? { ...this.flashCurrent } : null,
      brokenCount: this.brokenCount
    };
  }
  multiplier() {
    const m = 1 + this.brokenCount * MEAT.multiplierPerBreak + this.registeredPoses.length * MEAT.multiplierPerPose + this.objectsBroken * MEAT.multiplierPerObject;
    return Math.min(MEAT.multiplierMax, Math.round(m * 100) / 100);
  }
  activate(s) {
    const pendingGestures = this.pendingGestures;
    const pendingObjects = this.pendingObjects;
    this.reset();
    this.active = true;
    this.maxRotations = Math.max(0, s.rotations);
    this.maxFlightDist = Math.max(0, s.flightDist);
    this.prevBill = Math.max(0, s.bill);
    this.prevBroken = Math.max(0, s.brokenCount);
    this.bill = this.prevBill;
    this.brokenCount = this.prevBroken;
    this.poseName = s.pose || "none";
    for (const g of pendingGestures)
      this.addGesture(g);
    for (const o of pendingObjects)
      this.addObjectBreak(o.label, o.points);
  }
  close() {
    this.active = false;
    this.closed = true;
    this.comboLeft = 0;
  }
  pushFlash(text) {
    if (this.flashCurrent?.text === text)
      return;
    if (this.flashQueue[this.flashQueue.length - 1] === text)
      return;
    this.flashQueue.push(text);
    if (!this.flashCurrent)
      this.nextFlash();
  }
  nextFlash() {
    const text = this.flashQueue.shift();
    if (text === undefined)
      return;
    this.flashCurrent = { text, n: ++this.flashSeq };
    this.flashTimer = MEAT.flashSeconds;
  }
}

