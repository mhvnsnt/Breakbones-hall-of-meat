#!/usr/bin/env python3
"""M-Endorphin arena physics: ropes / mat / apron / turnbuckle pad / post.
Dec 18, 2026, lane 2/3. Endorphin shell, 2K-quality parts, visual stripped:
every arena part a body can lean on, climb, land on or rebound off is a
physical object here; animation reads its state, never scripts around it.

PROVENANCE (searched workspace docs Dec 18: m-endorphin/docs/
HELD_MATERIAL_INVENTORY.md, phase2/move-ik/ROPE_ZONING_SYSTEMS.md,
phase2/arena/ARENA_SYSTEM.md, yaw-surfaces SURFACES_INVENTORY.md):
  FILE-GIVEN / HELD (decoded Havok 2K26 .hkt set, per those docs):
    rope heights bottom/middle/top = 0.4531 / 0.9031 / 1.3531 m
    rope collision capsule r = 0.099 m x 5.8 m, friction 0,
      restitution 0.3984 (2K22 ring_break value)
    rope rig 25 bones, 0.208 m apart  -> span 24*0.208 = 4.992 m
    ring posts at +/-2.118 m; 12 ropes / 12 turnbuckles
    ring mat: 50 kg slider, +/-0.08 m travel, friction 1.75
    broken-rope droop measured (value not in searched docs)
  NOT HELD (stated plainly in ROPE_ZONING_SYSTEMS.md s1): rope stiffness /
    damping / tension are in NO held data file - compiled-code behaviour
    in retail. Same for pad/apron/post stiffness. Every such number below
    is a LABELLED ESTIMATE [EST] with its basis, never a 2K file value.
    BANNON stand-in kit values on record: 17-node chains, 0.056 m sag,
    0.2 m bow [TUNE].
  Note held span figures disagree (capsule 5.8 m vs rig span 4.992 m vs
  post-to-post 4.236 m); span is a parameter, default = rig span.

Models (industry standard forms, cf. taut-string / spring-damper contact
in Havok/PhysX/Rapier):
  Rope: taut string, pretension T0 + axial stiffness EA. Transverse point
    load F at fraction u=a/L:  F = k1*d + k3*d^3 with
      k1 = T0*L/(a*b)            (linear string stiffness, a+b=L)
      k3 = EA*L/(2*a^2*b^2) * (a^3+b^3)/L ... reduced below to the
           standard midpoint form scaled by position factor.
    Midpoint check: k1=4T0/L, k3=8EA/L^3 (geometric stiffening).
    Unloaded shape: catenary approx parabola, sag = w*L^2/(8*T0),
    w = mu*g; visual slack sag parameter defaults to BANNON 0.056 m.
    Dynamics: point mass on the nonlinear spring + viscous damping,
    RK4 at caller dt. Rebound velocity from stored elastic energy
    U = k1 d^2/2 + k3 d^4/4, scaled by efficiency eta [EST, anchored
    to held capsule restitution 0.3984 as lower bound for chain return].
  Mat / apron / pad: spring-damper depression with travel cap and
    bottom-out stiffening (mat cap = held +/-0.08 m slider travel).
  Post: near-rigid spring; deflection reported in mm, restitution for
    body bounce [EST].
"""
import math

G = 9.81

# ---- HELD (file-given, see header) ----
ROPE_HEIGHTS = {'bottom': 0.4531, 'middle': 0.9031, 'top': 1.3531}  # m
ROPE_CAPSULE_R = 0.099          # m
ROPE_CAPSULE_FRICTION = 0.0
ROPE_CAPSULE_RESTITUTION = 0.3984   # 2K22 ring_break
ROPE_RIG_BONES, ROPE_RIG_SPACING = 25, 0.208
ROPE_SPAN_RIG = (ROPE_RIG_BONES - 1) * ROPE_RIG_SPACING   # 4.992 m
POST_X = 2.118                  # posts at +/- this, m
MAT_SLIDER_MASS = 50.0          # kg
MAT_TRAVEL = 0.08               # m, +/- slider travel
MAT_FRICTION = 1.75

# ---- LABELLED ESTIMATES [EST] (no 2K values held) ----
ROPE_T0 = 2400.0        # N pretension [EST: 90 kg lean ~0.3 m deflection
                        # at midpoint, 0.2 m bow order of BANNON kit]
ROPE_EA = 140000.0       # N axial stiffness, steel cable + tape [EST]
ROPE_MU = 0.55          # kg/m linear density [EST]
ROPE_SLACK_SAG = 0.056  # m unloaded visual sag [BANNON TUNE on record]
ROPE_ZETA = 0.07        # damping ratio, chain + body contact [EST]
ROPE_ETA = 0.72         # elastic energy return efficiency [EST; held
                        # capsule e=0.3984 is contact-only lower bound]
MAT_K = 75000.0         # N/m canvas+padding [EST: 90 kg landing ~5-7 cm]
MAT_ZETA = 0.32         # [EST, foam/canvas hysteresis]
MAT_K_BOTTOM = 260000.0 # N/m past held 0.08 m travel (bottom-out) [EST]
APRON_K = 300000.0       # N/m canvas over wood boards [EST, ~3x mat]
APRON_ZETA = 0.22       # [EST]
APRON_TRAVEL = 0.025    # m before board-hard [EST]
PAD_K = 16000.0         # N/m turnbuckle pad foam [EST]
PAD_ZETA = 0.38         # [EST]
PAD_THICKNESS = 0.12    # m [EST]
PAD_TRAVEL = 0.075      # m max compression before post-hard [EST]
POST_K = 2.2e6          # N/m steel post lateral at rope height [EST]
POST_RESTITUTION = 0.35 # body bounce off post [EST, cf SURFACES post e]


# ============================== ROPE ==============================
def rope_stiffness(u=0.5, span=ROPE_SPAN_RIG, T0=ROPE_T0, EA=ROPE_EA):
    """(k1, k3) for transverse point load at fraction u along span.
    k1 = T0*L/(a*b); midpoint k3 = 8EA/L^3, scaled by (0.25/(u(1-u)))^2
    position factor (exact midpoint, stiffer near anchors - chain solver
    behaviour the docs require at the turnbuckle perch)."""
    u = min(max(u, 0.02), 0.98)
    a, b = u * span, (1 - u) * span
    k1 = T0 * span / (a * b)
    k3 = (8.0 * EA / span**3) * (0.25 / (u * (1 - u)))**2
    return k1, k3

def rope_force(deflection, u=0.5, span=ROPE_SPAN_RIG):
    k1, k3 = rope_stiffness(u, span)
    return k1 * deflection + k3 * deflection**3

def rope_deflection_static(force, u=0.5, span=ROPE_SPAN_RIG):
    """Solve k3 d^3 + k1 d - F = 0 (Newton, monotone)."""
    k1, k3 = rope_stiffness(u, span)
    d = force / k1
    for _ in range(50):
        f = k3 * d**3 + k1 * d - force
        d -= f / (3 * k3 * d * d + k1)
    return d

def rope_energy(deflection, u=0.5, span=ROPE_SPAN_RIG):
    k1, k3 = rope_stiffness(u, span)
    return 0.5 * k1 * deflection**2 + 0.25 * k3 * deflection**4

def rope_rebound_velocity(deflection, mass, u=0.5, span=ROPE_SPAN_RIG,
                          eta=ROPE_ETA):
    """Speed the rope returns to a mass released from deflection d:
    v = sqrt(2*eta*U/m). Direction = opposite deflection."""
    return math.sqrt(2.0 * eta * rope_energy(deflection, u, span) / mass)

def rope_catenary_sag(span=ROPE_SPAN_RIG, T0=ROPE_T0, mu=ROPE_MU):
    """Parabolic catenary approx, unloaded self-weight sag (m).
    With [EST] T0 this is ~0.012 m; visual slack sag default 0.056 m
    (BANNON TUNE) implies extra slack - both reported, neither hidden."""
    return mu * G * span**2 / (8.0 * T0)

def rope_shape(deflection, u=0.5, span=ROPE_SPAN_RIG, n=25,
               slack_sag=ROPE_SLACK_SAG):
    """Node offsets (x along span, transverse offset) for the 25-bone rig:
    piecewise-linear string deflection (exact for taut string point load)
    + parabolic slack sag. Returns list of (x, offset)."""
    out = []
    for i in range(n):
        x = span * i / (n - 1); f = x / span
        tri = deflection * (f / u if f <= u else (1 - f) / (1 - u))
        sag = slack_sag * 4 * f * (1 - f)
        out.append((round(x, 4), tri + sag))
    return out

def simulate_rope_load(mass, v_in, u=0.5, span=ROPE_SPAN_RIG, dt=1/240,
                       t_max=2.0, zeta=ROPE_ZETA, gravity_load=0.0):
    """Mass driven into rope at v_in (lean/whip/springboard load), RK4.
    gravity_load: constant force fraction already on rope (lean weight).
    Returns dict with t/d/v series + peak deflection, rebound velocity
    (speed leaving contact, d back through static equilibrium), period."""
    k1, k3 = rope_stiffness(u, span)
    d_eq = rope_deflection_static(gravity_load, u, span) if gravity_load else 0.0
    c = 2 * zeta * math.sqrt(k1 * mass)
    def acc(d, v):
        return (gravity_load - k1 * d - k3 * d**3 - c * v) / mass
    d, v, t = d_eq, v_in, 0.0
    ts, ds, vs = [0.0], [d], [v]
    rebound_v, t_peak = None, None
    while t < t_max:
        # RK4
        a1 = acc(d, v);            d1, v1 = v, a1
        a2 = acc(d + d1*dt/2, v + v1*dt/2); d2, v2 = v + v1*dt/2, a2
        a3 = acc(d + d2*dt/2, v + v2*dt/2); d3, v3 = v + v2*dt/2, a3
        a4 = acc(d + d3*dt, v + v3*dt);     d4, v4 = v + v3*dt, a4
        d += dt/6*(d1+2*d2+2*d3+d4); v += dt/6*(v1+2*v2+2*v3+v4); t += dt
        ts.append(t); ds.append(d); vs.append(v)
        if t_peak is None and v < 0 and d > d_eq:
            t_peak = t
        if t_peak is not None and d <= d_eq and v < 0:
            rebound_v = -v; break
    peak = max(ds)
    return dict(t=ts, deflection=ds, velocity=vs, peak_deflection_m=peak,
                peak_force_N=rope_force(peak, u, span),
                rebound_velocity_m_s=rebound_v,
                contact_time_s=t if rebound_v else None,
                static_deflection_m=d_eq,
                energy_stored_J=rope_energy(peak, u, span),
                u=u, span_m=span, mass_kg=mass, v_in_m_s=v_in)


# ==================== MAT / APRON / PAD (spring-damper) ====================
def _simulate_depression(mass, v_in, k, zeta, travel, k_bottom,
                         dt=1/480, t_max=1.5, gravity=True):
    """Body mass landing at v_in on spring-damper surface. Depression x>=0
    down. Force = k*x (+k_bottom past travel) + c*v; gravity keeps body
    settled at static depression mg/k after bounce. RK4."""
    c = 2 * zeta * math.sqrt(k * mass)
    def acc(x, v):
        f = k * x + (k_bottom * (x - travel) if x > travel else 0.0) + c * v
        return (mass * G if gravity else 0.0) - f
    def accm(x, v): return acc(x, v) / mass
    x, v, t = 0.0, v_in, 0.0
    ts, xs, vs = [0.0], [0.0], [v]
    peak, t_peak, rebound_v = 0.0, None, None
    while t < t_max:
        a1 = accm(x, v);                 x1, v1 = v, a1
        a2 = accm(x+x1*dt/2, v+v1*dt/2); x2, v2 = v+v1*dt/2, a2
        a3 = accm(x+x2*dt/2, v+v2*dt/2); x3, v3 = v+v2*dt/2, a3
        a4 = accm(x+x3*dt, v+v3*dt);     x4, v4 = v+v3*dt, a4
        x += dt/6*(x1+2*x2+2*x3+x4); v += dt/6*(v1+2*v2+2*v3+v4); t += dt
        if x < 0: x = 0.0
        ts.append(t); xs.append(x); vs.append(v)
        if x > peak: peak, t_peak = x, t
        if rebound_v is None and t_peak and x <= 0.001 and v < 0:
            rebound_v = -v
        if t > 0.6 and abs(v) < 0.01 and abs(x - mass*G/k) < 0.002:
            break
    peak_force = k * peak + (k_bottom*(peak-travel) if peak > travel else 0)
    return dict(t=ts, depression=xs, velocity=vs, peak_depression_m=peak,
                peak_force_N=peak_force, peak_decel_g=peak_force/(mass*G),
                rebound_velocity_m_s=rebound_v, t_peak_s=t_peak,
                static_depression_m=mass*G/k, bottomed_out=bool(peak > travel),
                mass_kg=mass, v_in_m_s=v_in)

def simulate_mat_landing(mass, v_in, **kw):
    """Mat depression; travel reference = HELD +/-0.08 m slider travel (axis not stated in searched docs; used as depression bottom-out reference, flagged)."""
    r = _simulate_depression(mass, v_in, MAT_K, MAT_ZETA, MAT_TRAVEL,
                             MAT_K_BOTTOM, **kw)
    r.update(surface='mat', k_N_m=MAT_K, travel_m=MAT_TRAVEL,
             travel_provenance='HELD +/-0.08 m slider; k/zeta [EST]')
    return r

def simulate_apron_landing(mass, v_in, **kw):
    r = _simulate_depression(mass, v_in, APRON_K, APRON_ZETA, APRON_TRAVEL,
                             MAT_K_BOTTOM, **kw)
    r.update(surface='apron', k_N_m=APRON_K, travel_m=APRON_TRAVEL,
             travel_provenance='[EST] canvas over wood')
    return r

def simulate_pad_compression(mass, v_in, **kw):
    """Turnbuckle pad: horizontal impact, no gravity preload."""
    r = _simulate_depression(mass, v_in, PAD_K, PAD_ZETA, PAD_TRAVEL,
                             POST_K/10, gravity=False, **kw)
    r.update(surface='turnbuckle_pad', k_N_m=PAD_K, travel_m=PAD_TRAVEL,
             thickness_m=PAD_THICKNESS, provenance='[EST] foam pad')
    return r

def post_deflection(force):
    """Steel post lateral deflection (m) under lateral force; near-rigid."""
    return force / POST_K

def climb_loads(mass, rope='middle', u=0.5):
    """Static rope deflection under climber weight fractions: feet on
    rope (full weight), hands+feet shared, perch at corner (u near
    anchor = stiffer). Used by climbing state machine load checks."""
    w = mass * G
    return dict(rope=rope, height_m=ROPE_HEIGHTS[rope], mass_kg=mass,
                full_weight_deflection_m=rope_deflection_static(w, u),
                shared_60pct_deflection_m=rope_deflection_static(0.6*w, u),
                corner_u012_deflection_m=rope_deflection_static(w, 0.12),
                rebound_if_released_m_s=rope_rebound_velocity(
                    rope_deflection_static(w, u), mass, u))

if __name__ == '__main__':
    print('rope sag catenary [EST T0] %.3f m, slack sag %.3f m [TUNE]'
          % (rope_catenary_sag(), ROPE_SLACK_SAG))
    for name, fn in [('lean 90kg v2.2', lambda: simulate_rope_load(90, 2.2, gravity_load=0.45*90*G)),
                     ('whip 90kg v4.5', lambda: simulate_rope_load(90, 4.5)),
                     ('springboard load 80kg', lambda: simulate_rope_load(80, 1.6, gravity_load=80*G))]:
        r = fn(); print(name, 'peak %.3f m force %.0f N rebound %s m/s contact %s s'
              % (r['peak_deflection_m'], r['peak_force_N'],
                 None if r['rebound_velocity_m_s'] is None else round(r['rebound_velocity_m_s'],2),
                 None if r['contact_time_s'] is None else round(r['contact_time_s'],3)))
    for name, r in [('mat German-ish 90kg v3.2', simulate_mat_landing(90, 3.2)),
                    ('apron 90kg v3.2', simulate_apron_landing(90, 3.2)),
                    ('pad 28kg v2.6', simulate_pad_compression(28, 2.6))]:
        print(name, 'peak %.3f m force %.0f N %.1f g bottomed %s'
              % (r['peak_depression_m'], r['peak_force_N'], r['peak_decel_g'], r['bottomed_out']))
    print('post deflection at 3000 N: %.4f m' % post_deflection(3000))
    print(climb_loads(80, 'middle')); print(climb_loads(80, 'top'))
