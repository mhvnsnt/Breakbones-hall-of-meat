"""Run directly with NumPy. Compare componentwise shader equations, not GPU timings."""
import numpy as np


def half(x):
    return x.astype(np.float16).astype(np.float32)


def project(x, y, z, optimized):
    d = np.maximum(abs(x) + abs(y) + (abs(z) if optimized else z), 1e-5)
    p, q = x / d, y / d
    return (p + q) * .5 + .5, (p - q) * .5 + .5


def decode(x):
    return np.maximum.reduce([x*(255/1023), x*(510/1023)-64/1023,
                              x*(387*255/(96*1023))-259/1023,
                              x*(508*255/(63*1023))+1-508*255/(63*1023)])


def atlas(x):
    lines = [half(half(x*half(np.float32(m/255))) + half(np.float32(b/255)))
             for m, b in [(1023, 0), (511.5, 32), (255.75, 64), (127.875, 128)]]
    return np.clip(np.minimum.reduce(lines), 0, 1)


def sweep():
    # Componentwise RGB. Vary direction, light and coefficients independently.
    axis = np.arange(-128, 129, dtype=np.float32) / 128
    x, y = np.meshgrid(axis, axis)
    worst = np.zeros((3, 2, 2))
    mutants = np.zeros(3)
    for seed in (3107, 3119, 3121):
        rng = np.random.default_rng(seed)
        def sample():
            return rng.random(x.shape, dtype=np.float32)
        for z, distance in [(0, 1), (1e-8, .001), (.1, 2000), (1, 1e5)]:
            a, b, c = x*distance, y*distance, np.float32(z*distance)
            u, v = project(a, b, c, False)
            s, t = project(a, b, c, True)
            assert np.array_equal(u, s) and np.array_equal(v, t)
            facing = c / np.sqrt(np.maximum(a*a+b*b+c*c, 1e-5))
            tex, tint, light, opacity = sample(), sample(), sample(), sample()
            sky = half((u + 2*v)/3)
            mean = np.clip(sky*sky + (sample()-.5)*.0004, 0, 1) if z < .1 else sample()
            at, by = sample(), 4*sample()-2
            for mode in range(3):
                for fresnel in range(2):
                    def shade(new, exposure, power, error=0):
                        root = half(((s if new else u) + 2*(t if new else v))/3)
                        diff = root*root - mean
                        if error == 1:
                            diff = half(half(root*root)-half(mean))
                        color = tex
                        if mode == 1:
                            color = decode(tex if new and not fresnel else np.clip(tex, 0, 1))
                        gain = exposure if mode != 2 else 1
                        base = color*tint*gain
                        if mode == 2:
                            base = base**2.2
                        base += (at*gain + base*by)*diff
                        if mode == 2:
                            rgb = half(half(np.maximum(base, 0)**(1/2.2))*half(light*exposure))
                        else:
                            rgb = atlas(half(half(base)*half(light)))
                        alpha = opacity*tint
                        if fresnel:
                            f = np.maximum(1-facing, 0) if new else 1-np.clip(facing, 0, 1)
                            alpha = np.clip(.1 + .7*f**(5 if error == 2 else power), 0, 1)
                        return np.clip(rgb, 0, 1), alpha
                    for exposure, power in [(.03125, 2), (1, 3), (4, 3), (16, 5)]:
                        before = shade(False, exposure, power)
                        after = shade(True, exposure, power)
                        err = [np.max(abs(i-j)) for i, j in zip(before, after)]
                        worst[mode, fresnel] = np.maximum(worst[mode, fresnel], err)
                        if mode == 2 and fresnel:
                            for k in (0, 1):
                                mutant = shade(True, exposure, power, k+1)
                                mutants[k] = max(mutants[k], np.max(abs(before[k]-mutant[k])))
    # A 2000-unit edge, eye 10 units above one corner, perspective-correct
    # barycentric weights. Normalizing before interpolation changes the sky UV.
    vertices = np.array([[0, 0, 10], [2000, 0, 10], [0, 2000, 10]], dtype=np.float32)
    weights = np.array([[1-i/256-j/256, i/256, j/256] for i in range(257)
                        for j in range(257-i)], dtype=np.float32)
    normalized = vertices / np.linalg.norm(vertices, axis=1, keepdims=True)
    ref = np.array(project(*(weights @ vertices).T, False))
    changed = np.array(project(*(weights @ normalized).T, True))
    mutants[2] = np.max(abs(ref-changed))
    print("max RGB/alpha by lighting and alpha mode", worst.tolist())
    print("mutants: FP16 delta, fixed power, vertex normalization", mutants.tolist())
    assert np.all(worst <= 1/255) and np.all(mutants > 1/255)


if __name__ == "__main__":
    sweep()
