# SPDX-License-Identifier: GPL-3.0-only
"""Fixed binary64 inputs and independent references for the Session 1 benchmark."""
from decimal import Decimal as D, localcontext

FLAT = [[-2, 0, 0, 0, 2, 0]]
BOWL = [[-2, 2, 0, -2, 2, 2]]
WEDGE = [[-4, 2, -2, 1, 0, 0], [0, 0, 2, 1, 4, 2]]
SKEW = [[-2, 4, -1, -4, 2, 4]]


def cases():
    # State is x, y, vx, vy, gravity. All runs are elastic.
    def case(name, state, reference, n, *, poly=None, bound=2, segments=None, **extra):
        return dict(name=name, state=state, reference=reference, limit=n, restitution=1,
                    coefficients=poly, xmax=bound if poly else segments[-1][4],
                    segments=segments, **extra)

    for mode in ("core", "live"):
        floor = dict(poly=[0]) if mode == "core" else dict(segments=FLAT, playback_only=True)
        yield case("vertical-" + mode, [0, 1, 0, 0, 10], "flat", 100000, **floor)
    yield case("moving-flat", [0, 1, 0.1, 0, 10], "flat", 100000, poly=[0], bound=10000)
    yield case("bowl-dyadic", [0, 1, 1, 0, 1], "symmetric", 100000, poly=[0, 0, 0.5])
    for name, curve in (("poly", dict(poly=[0, 0, 0.5])), ("bezier", dict(segments=BOWL))):
        yield case("bowl-" + name, [0, 0.75, 1, 0, 2], "symmetric", 100000, **curve)
    yield case("CF-E1", [0.12, 0.0108, 0.55, 0.45, 10], "parabola", 1000,
               poly=[0, 0, 0.75], bound=100)
    yield case("off-centre", [0, 1, 0.25, 0, 2], "skew", 100000, segments=SKEW)
    for label, delta in (("wedge", 0), ("wedge-neighbour", 2**-40)):
        yield case(label, [0, 1, 0.375 + delta, 0, 2], "wedge", 64, segments=WEDGE)

    # Gap along x=t is (t-c)^2 - d2. All constants are exactly representable.
    for name, d2 in (("separated", 2**-10), ("close", 2**-36), ("tangent", 0),
                     ("near-miss", -2**-36)):
        c = 43/128
        a = 1 - c*c + d2
        yield case(name, [0, 1, 1, 0, 2], "pair", 1, segments=[[0, a, .5, a+c, 1, a+2*c-2]],
                   centre=c, half_gap_squared=d2)
    for label, g in (("sub-graze", 2**-30), ("above-graze", 2**-29)):
        yield case(label, [0, g/2, 0, 0, g], "threshold", 1, segments=FLAT, playback_only=True)
    # From the floor, leave at t=0, return at t=1 at a shared endpoint, then exit.
    yield case("joint-exit", [0, 0, 1, 1, 2], "joint", 3,
               segments=[[0, 0, .5, 0, 1, 0], [1, 0, 1.25, 0, 1.5, 0]])


def estimate(case, precision):
    """Only these convex graphs. The gap is strictly concave between contacts."""
    with localcontext() as ctx:
        ctx.prec = precision
        kind = case["reference"]
        x, y, vx, vy, g = map(D, case["state"])
        t = D(0)

        def surface(z):
            if kind == "wedge":
                return abs(z)/2, D(1 if z > 0 else -1)/2
            # X = -2 + 2u + 2u², Y = 4(2u-1)². Invert X analytically.
            u = ((5 + 2*z).sqrt() - 1)/2
            return 4*(2*u-1)**2, 16*(2*u-1)/(2+4*u)

        for _ in range(min(case["limit"], 64 if kind != "parabola" else 1000)):
            if kind == "parabola":
                a = D(case["coefficients"][2])
                b, k = vy - 2*a*x*vx, g/2 + a*vx*vx
                dt = (b + (b*b + 4*k*(y-a*x*x)).sqrt())/(2*k)
                x += vx*dt
                y, slope = a*x*x, 2*a*x
            else:
                lo, hi = D(0), D(4)
                if vx:
                    rim = D(case["xmax"]) * (1 if vx > 0 else -1)
                    hi = min(hi, (rim-x)/vx)

                def gap(s):
                    return y + vy*s - g*s*s/2 - surface(x+vx*s)[0]

                if gap(hi) >= 0:
                    raise ValueError("unbracketed reference")
                for _ in range(precision*4):
                    dt = (lo + hi)/2
                    if dt == lo or dt == hi:
                        break
                    if gap(dt) > 0:
                        lo = dt
                    else:
                        hi = dt
                if lo == 0:
                    raise ValueError("unresolved departure")
                x += vx*dt
                y, slope = surface(x)
            vy -= g*dt
            impulse = 2*(vy - slope*vx)/(1 + slope*slope)
            vx, vy = vx + slope*impulse, vy - impulse
            t += dt
            yield t, x


def references(case):
    kind = case["reference"]
    _, h, vx, _, g = map(D, case["state"])
    n = case["limit"]
    if kind in ("flat", "symmetric"):
        fall = (2*h/g if kind == "flat" else 1/g).sqrt()
        def orbit():
            for i in range(n):
                t = (2*i+1)*fall
                x = vx*t if kind == "flat" else (-1)**i*vx*fall
                yield t, x
        return orbit(), dict(method="analytical", hits=n, hits_per_period=2 if kind == "symmetric" else 1)
    if kind in ("parabola", "skew", "wedge"):
        low, high = list(estimate(case, 55)), list(estimate(case, 90))
        diff = max(abs(a-b) for p, q in zip(low, high) for a, b in zip(p, q))
        if len(low) != len(high) or diff > D("1e-20"):
            raise ValueError("reference did not converge")
        return iter(high), dict(method="decimal", digits=[55, 90], hits=len(high),
                                max_disagreement=float(diff))
    points = []
    if kind == "pair" and case["half_gap_squared"] > 0:
        t = D(case["centre"]) - D(case["half_gap_squared"]).sqrt()
        points.append((t, t))
    if kind == "threshold" and g >= D("1e-9"):
        points.append((D(1), D(0)))
    if kind == "joint":
        points.append((D(1), D(1)))
    return iter(points), dict(method="analytical probe", hits=len(points))
