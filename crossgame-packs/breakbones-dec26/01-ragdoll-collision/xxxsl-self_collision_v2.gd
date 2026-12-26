class_name SelfCollisionV2
extends SkeletonModifier3D
## Self-collision avoidance v2 (Dec 13 recheck).
##
## Why v1 missed (measured, mesh-level): its colliders were sized for the
## BASE Genesis body (pelvis ellipsoid rx=0.195) but Eirie's approved
## tpl_body_eirie morph makes her hips rx=0.374, butt z=-0.286, thighs
## r=0.23. The detector literally did not cover her topology, so it
## reported "clear" while hands were 10-15 cm inside the mesh. It also
## sampled only 3 bone points (no fingertips), capped abduction at 16deg,
## and smoothed attack at 0.7/frame (lag during swing).
##
## v2 colliders are fitted to the morphed mesh itself (band slices of the
## actual topology, see SELF_COLLISION_RECHECK_REPORT.md): stacked
## ellipsoids hip->chest, tapered thigh/shin capsules, arm sample points
## along both segments + fingertips with mesh-measured flesh radii.
## Solver iterates abduction (shoulder, then elbow) against the colliders
## in the same frame, attack is instant, release is smoothed. Leg spread
## (hip abduction) resolves thigh-vs-thigh overlap the same way.
## No bones stripped; pose-correction layer only, commercial pattern.

var enabled_avoidance := true
var margin := 0.0
var max_shoulder_deg := 34.0
var max_elbow_deg := 24.0
var max_leg_deg := 8.0
var debug_stats := {"l_pen": 0.0, "r_pen": 0.0, "l_deg": 0.0, "r_deg": 0.0,
	"l_pen_raw": 0.0, "r_pen_raw": 0.0, "leg_deg": 0.0}
var _smooth := {"leg": 0.0}
var _smooth_q := {"l": Quaternion.IDENTITY, "r": Quaternion.IDENTITY,
	"le": Quaternion.IDENTITY, "re": Quaternion.IDENTITY}
var _idx := {}

# [bone, local_offset, radii] fitted from morphed mesh bands y=0.80..1.45
const ELLIPSOIDS := [
	["hip", Vector3(-0.001, 0.223, 0.077), Vector3(0.344, 0.094, 0.213)],
	["hip", Vector3(-0.001, 0.083, 0.059), Vector3(0.328, 0.081, 0.213)],
	["abdomenLower", Vector3(-0.001, 0.008, -0.006), Vector3(0.283, 0.062, 0.190)],
	["abdomenUpper", Vector3(-0.001, 0.025, 0.023), Vector3(0.202, 0.056, 0.155)],
	["chestLower", Vector3(-0.001, 0.045, 0.035), Vector3(0.162, 0.050, 0.148)],
	["chestUpper", Vector3(-0.001, 0.015, 0.049), Vector3(0.146, 0.062, 0.149)],
]
# [bone_a, bone_b, t0, t1, radius] tapered leg capsules, mesh-measured
const LEG_CAPSULES := [
	["ThighBend", "Shin", 0.0, 0.55, 0.172],
	["ThighBend", "Shin", 0.5, 1.0, 0.145],
	["Shin", "Foot", 0.0, 0.6, 0.155],
	["Shin", "Foot", 0.55, 1.0, 0.105],
]

func _bone(name: String) -> int:
	if not _idx.has(name):
		_idx[name] = get_skeleton().find_bone(name)
	return _idx[name]

func _pos(name: String) -> Vector3:
	return get_skeleton().get_bone_global_pose(_bone(name)).origin

func _seg_dist(p: Vector3, a: Vector3, b: Vector3) -> float:
	var ab := b - a
	var t := clampf((p - a).dot(ab) / maxf(ab.length_squared(), 0.0001), 0.0, 1.0)
	return p.distance_to(a + ab * t)

func _ellipsoid_pen(p: Vector3, center: Vector3, radii: Vector3, basis: Basis, point_r: float) -> float:
	var local := basis.transposed() * (p - center)
	# Ellipsoid SDF approximation (iq): sd = k0*(k0-1)/k1, signed.
	var k0 := Vector3(local.x / radii.x, local.y / radii.y, local.z / radii.z).length()
	var k1 := Vector3(local.x / (radii.x * radii.x), local.y / (radii.y * radii.y),
		local.z / (radii.z * radii.z)).length()
	if k1 < 0.0001:
		return point_r + minf(radii.x, minf(radii.y, radii.z))
	return point_r - k0 * (k0 - 1.0) / k1

## Collider world data, rebuilt once per frame from animated pose.
func _colliders() -> Array:
	var out := []
	for e in ELLIPSOIDS:
		var pose := get_skeleton().get_bone_global_pose(_bone(e[0]))
		out.append(["ell", pose * e[1], e[2], pose.basis.orthonormalized()])
	for side in ["l", "r"]:
		for c in LEG_CAPSULES:
			var a := _pos(side + c[0]).lerp(_pos(side + c[1]), c[2])
			var b := _pos(side + c[0]).lerp(_pos(side + c[1]), c[3])
			out.append(["cap", a, b, c[4]])
	return out

func _pen_at(p: Vector3, point_r: float, colliders: Array) -> float:
	var worst := -1.0
	for c in colliders:
		if c[0] == "ell":
			worst = maxf(worst, _ellipsoid_pen(p, c[1], c[2], c[3], point_r))
		else:
			worst = maxf(worst, point_r + c[3] - _seg_dist(p, c[1], c[2]))
	return worst

## Arm sample points [pos, flesh_radius, lever_arm_from_shoulder, is_forearm]
func _arm_points(side: String) -> Array:
	var sh := _pos(side + "ShldrBend")
	var el := _pos(side + "ForearmBend")
	var wr := _pos(side + "Hand")
	var pts := []
	# Upper-arm flesh against torso side is continuous-skin contact, not
	# clipping; only the elbow end drives correction (else the solver
	# raises the arm to T-pose trying to clear the shoulder joint).
	var pe := sh.lerp(el, 0.97)
	pts.append([pe, 0.055, pe.distance_to(sh), false])
	for t in [0.2, 0.45, 0.7, 0.92]:
		var p := el.lerp(wr, t)
		pts.append([p, 0.045, p.distance_to(sh), true])
	pts.append([wr, 0.042, wr.distance_to(sh), true])
	for tip in ["Index3", "Mid3", "Ring3", "Pinky3", "Thumb3"]:
		var p := _pos(side + tip)
		pts.append([p, 0.016, p.distance_to(sh), true])
	return pts

func _rot_about(p: Vector3, origin: Vector3, axis: Vector3, ang: float) -> Vector3:
	return origin + Basis(axis, ang) * (p - origin)

## Penetration + outward normal at a point (normal = push direction).
func _pen_normal(p: Vector3, point_r: float, colliders: Array) -> Array:
	var worst := -1.0
	var normal := Vector3.RIGHT
	for c in colliders:
		var pen: float
		var n: Vector3
		if c[0] == "ell":
			pen = _ellipsoid_pen(p, c[1], c[2], c[3], point_r)
			var local: Vector3 = c[3].transposed() * (p - c[1])
			var grad := Vector3(local.x / (c[2].x * c[2].x), local.y / (c[2].y * c[2].y),
				local.z / (c[2].z * c[2].z))
			n = (c[3] * grad).normalized()
		else:
			var ab: Vector3 = c[2] - c[1]
			var t := clampf((p - c[1]).dot(ab) / maxf(ab.length_squared(), 0.0001), 0.0, 1.0)
			var closest: Vector3 = c[1] + ab * t
			pen = point_r + c[3] - p.distance_to(closest)
			n = (p - closest).normalized()
		if pen > worst:
			worst = pen
			normal = n
	return [worst, normal]

## Solve shoulder+elbow correction for one arm. Correction is a rotation
## about the axis that pushes the worst contact point along its outward
## normal (abduction for side contact, flexion for front-of-hip contact,
## blend between) -- the commercial pose-correction pattern. Abduction
## alone cannot clear a hand crossing the front of the pelvis.
## Returns [shoulder_basis, elbow_basis, raw_pen, residual_pen]
func _solve_arm(side: String, colliders: Array) -> Array:
	var sh := _pos(side + "ShldrBend")
	var el := _pos(side + "ForearmBend")
	var pts := _arm_points(side)
	var raw := -1.0
	for pt in pts:
		raw = maxf(raw, _pen_at(pt[0], pt[1], colliders))
	var corr_sh := Basis.IDENTITY
	var corr_el := Basis.IDENTITY
	if not enabled_avoidance:
		return [corr_sh, corr_el, raw, raw]
	for iter in 14:
		var worst_pen := -1.0
		var worst_n := Vector3.RIGHT
		var worst_p := Vector3.ZERO
		var worst_fore := false
		var el_c: Vector3 = sh + corr_sh * (el - sh)
		for pt in pts:
			var p: Vector3 = sh + corr_sh * (pt[0] - sh)
			if pt[3]:
				p = el_c + corr_el * (p - el_c)
			var pn := _pen_normal(p, pt[1], colliders)
			if pn[0] > worst_pen:
				worst_pen = pn[0]
				worst_n = pn[1]
				worst_p = p
				worst_fore = pt[3]
		if worst_pen <= -margin:
			return [corr_sh, corr_el, raw, worst_pen]
		var need := worst_pen + margin
		var use_elbow := worst_fore and corr_sh.get_rotation_quaternion().get_angle() > deg_to_rad(12.0) \
			and corr_el.get_rotation_quaternion().get_angle() < deg_to_rad(max_elbow_deg)
		var origin := el_c if use_elbow else sh
		var r := worst_p - origin
		if r.length() < 0.08:
			r = worst_p - sh
			origin = sh
			use_elbow = false
		var axis := r.cross(worst_n)
		if axis.length() < 0.001:
			return [corr_sh, corr_el, raw, worst_pen]
		axis = axis.normalized()
		var eff := absf(worst_n.dot(axis.cross(r.normalized())))
		var ang := minf(asin(clampf(need * 1.1 / (r.length() * maxf(eff, 0.4)), 0.0, 0.7)), deg_to_rad(8.0))
		if use_elbow:
			corr_el = Basis(axis, ang) * corr_el
		else:
			corr_sh = Basis(axis, ang) * corr_sh
		if corr_sh.get_rotation_quaternion().get_angle() > deg_to_rad(max_shoulder_deg):
			return [corr_sh, corr_el, raw, worst_pen]
	return [corr_sh, corr_el, raw, 0.0]

func _apply_basis(side: String, bone_suffix: String, corr: Basis, origin := Vector3.INF) -> void:
	if corr.get_rotation_quaternion().get_angle() <= 0.0005:
		return
	var idx := _bone(side + bone_suffix)
	var gp := get_skeleton().get_bone_global_pose(idx)
	var org := gp.origin if origin == Vector3.INF else origin
	get_skeleton().set_bone_global_pose_override(idx, Transform3D(corr * gp.basis, org), 1.0, true)

func _apply(side: String, bone_suffix: String, ang: float) -> void:
	if ang <= 0.0005:
		return
	var sign := 1.0 if side == "l" else -1.0
	var idx := _bone(side + bone_suffix)
	var gp := get_skeleton().get_bone_global_pose(idx)
	var rot := Basis(Vector3.BACK, sign * ang)
	get_skeleton().set_bone_global_pose_override(idx, Transform3D(rot * gp.basis, gp.origin), 1.0, true)

func _process_modification() -> void:
	if get_skeleton() == null:
		return
	for side0 in ["l", "r"]:
		for suf in ["ShldrBend", "ForearmBend", "ThighBend"]:
			get_skeleton().set_bone_global_pose_override(_bone(side0 + suf), Transform3D.IDENTITY, 0.0, false)
	var colliders := _colliders()
	for side in ["l", "r"]:
		var sol := _solve_arm(side, colliders)
		debug_stats[side + "_pen_raw"] = sol[2]
		debug_stats[side + "_pen"] = sol[3]
		# Instant attack, smoothed release (quaternion slerp).
		for pair in [[side, sol[0]], [side + "e", sol[1]]]:
			var cur_q: Quaternion = _smooth_q[pair[0]]
			var tgt_q: Quaternion = pair[1].get_rotation_quaternion()
			if tgt_q.get_angle() >= cur_q.get_angle():
				_smooth_q[pair[0]] = tgt_q
			else:
				_smooth_q[pair[0]] = cur_q.slerp(tgt_q, 0.35)
		debug_stats[side + "_deg"] = rad_to_deg(_smooth_q[side].get_angle())
		var corr_sh := Basis(_smooth_q[side])
		var corr_el := Basis(_smooth_q[side + "e"])
		_apply_basis(side, "ShldrBend", corr_sh)
		var el_r: Vector3 = _pos(side + "ShldrBend") + corr_sh * (_pos(side + "ForearmBend") - _pos(side + "ShldrBend"))
		_apply_basis(side, "ForearmBend", corr_el * corr_sh, el_r)
	# Leg spread: thigh capsules overlap -> hip abduction both legs.
	var leg_target := 0.0
	if enabled_avoidance:
		var la := _pos("lThighBend").lerp(_pos("lShin"), 0.3)
		var ra := _pos("rThighBend").lerp(_pos("rShin"), 0.3)
		var overlap := 0.145 + 0.145 - la.distance_to(ra)
		if overlap > 0.0:
			leg_target = clampf(asin(clampf(overlap * 0.5 * 1.1 / 0.30, 0.0, 0.6)), 0.0, deg_to_rad(max_leg_deg))
	var leg_cur: float = _smooth["leg"]
	leg_cur = leg_target if leg_target > leg_cur else lerpf(leg_cur, leg_target, 0.18)
	_smooth["leg"] = leg_cur
	debug_stats["leg_deg"] = rad_to_deg(leg_cur)
	_apply("l", "ThighBend", leg_cur)
	_apply("r", "ThighBend", leg_cur)
