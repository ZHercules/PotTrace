"""PotPlayer speed controls and diagnostics for isolated CFR tests only."""


def speed_steps(start, target):
    # Command 10246 (Z) also recalls the previous speed when already at
    # normal speed. These fixtures start at 1x with the default 0.1x step.
    steps = round((target - start) * 10)
    return [10248 if steps > 0 else 10247] * abs(steps)


def live_verified(target, media_ms, elapsed_ms, views, rendered, submitted, draws):
    return (elapsed_ms >= 4000 and abs(media_ms / elapsed_ms - target) < .05
            and views > 0 and rendered > 0 and submitted == draws == 0)


def rate_hint(media_ms, elapsed_ms, views, fps):
    """Report a possible non-unit speed, never infer the configured setting."""
    if elapsed_ms < 2500 or fps <= 0:
        return None
    speed = media_ms / elapsed_ms
    observed = 1000 * views / (fps * elapsed_ms)
    # A position query can be ~500 ms stale. A reduced callback count
    # alone could also be lost views. Never excuse a failed reserve check.
    if .2 <= speed <= 4 and abs(speed - 1) > .05 and abs(observed - speed) <= .04:
        return speed
    return None
