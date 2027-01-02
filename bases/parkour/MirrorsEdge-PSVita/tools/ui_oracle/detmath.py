"""Fixed-precision transcendental math for the AVM1 easing library."""

from decimal import Context, Decimal, localcontext
import math


# Sufficient for range reduction of any finite binary64 input plus guard digits.
PI = Decimal(
    "3.141592653589793238462643383279502884197169399375105820974944592307816406286"
    "208998628034825342117067982148086513282306647093844609550582231725359408128"
    "481117450284102701938521105559644622948954930381964428810975665933446128475"
    "648233786783165271201909145648566923460348610454326648213393607260249141273"
    "724587006606315588174881520920962829254091715364367892590360011330530548820"
)
CONTEXT = Context(prec=50)
NAN = float("nan")


def reduced(value):
    with localcontext(Context(prec=370)):
        period = PI * 2
        angle = (Decimal.from_float(abs(value)) + PI) % period - PI
        return angle if value >= 0 else -angle


def series(value, cosine=False):
    term = Decimal(1) if cosine else value
    total = term
    square = value * value
    index = 0 if cosine else 1
    while term:
        index += 2
        term *= -square / (index * (index - 1))
        summed = total + term
        if summed == total:
            return total
        total = summed
    return total


def trig(value, mode):
    if not math.isfinite(value):
        return NAN
    if value == 0:
        return 1.0 if mode == "cos" else value
    angle = reduced(value)
    with localcontext(CONTEXT):
        if mode == "sin":
            return float(series(angle))
        if mode == "cos":
            return float(series(angle, cosine=True))
        return float(series(angle) / series(angle, cosine=True))


def sin(value):
    return trig(value, "sin")


def cos(value):
    return trig(value, "cos")


def tan(value):
    return trig(value, "tan")


def asin(value):
    if not -1 <= value <= 1:
        return NAN
    with localcontext(CONTEXT):
        x = Decimal.from_float(abs(value))
        if x == 1:
            return math.copysign(float(PI / 2), value)
        # asin(x) = 2*atan(x/(1+sqrt(1-x*x))). Halve the atan
        # argument again so the alternating series converges quickly.
        x = x / (1 + (1 - x * x).sqrt())
        x = x / (1 + (1 + x * x).sqrt())
        total, power, index = x, x, 1
        while power:
            index += 2
            power *= -x * x
            updated = total + power / index
            if updated == total:
                break
            total = updated
        return math.copysign(float(total * 4), value)


def pow(base, exponent):
    if exponent == 0:
        return 1.0
    if math.isnan(base) or math.isnan(exponent):
        return NAN
    magnitude = abs(base)
    if math.isinf(exponent):
        if magnitude == 1:
            return NAN
        return float("inf") if (magnitude > 1) == (exponent > 0) else 0.0
    integral = exponent.is_integer()
    negative = math.copysign(1, base) < 0 and integral and int(exponent) % 2
    if not magnitude or math.isinf(magnitude):
        result = float("inf") if math.isinf(magnitude) == (exponent > 0) else 0.0
    elif base < 0 and not integral:
        return NAN
    else:
        with localcontext(CONTEXT):
            x = Decimal.from_float(magnitude)
            y = Decimal.from_float(exponent)
            log = x.ln() * y
            if log > 710:
                result = float("inf")
            elif log < -750:
                result = 0.0
            else:
                result = float(log.exp())
    return -result if negative else result
