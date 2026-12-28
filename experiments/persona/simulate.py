"""Eksperimen PAD-V. Setiap stimulus aktif satu detik, lalu habis."""
import csv
from math import exp, sqrt
from pathlib import Path

OUT = Path(__file__).resolve().parent
BASE, ATTACK, RELEASE, RECOVERY = .25, .8, .9, .06
# arah PAD, modulasi sensitivitas, pengaruh vigilance, waktu peluruhan (s)
EMOTIONS = {
    "fear": ((-3, 3, -3), .50, .90, 12),
    "anger": ((-3, 3, 3), .15, .35, 9),
    "joy": ((4, 3, 1), -.10, -.20, 15),
    "relief": ((4, -2, 1), .20, -.75, 10),
}


def clamp(x, lo=0., hi=1.):
    return max(lo, min(hi, x))


def norm(v):
    return sqrt(sum(x*x for x in v))


def point(levels, sign):
    vector = [0.] * 3
    radius = 0.
    for name, weight in levels.items():
        direction = EMOTIONS[name][0]
        if direction[0] * sign > 0:
            radius = max(radius, weight)
            for i, x in enumerate(direction):
                vector[i] += weight * x / norm(direction)
    length = norm(vector)
    return [radius*x/length for x in vector] if length else vector


def simulate(events, duration=100, modulation=True, habituation=True):
    # events[t] berlaku pada interval [t, t+1). Hanya input baru membentuk Q.
    v = BASE
    levels = dict.fromkeys(EMOTIONS, 0.)
    history = {}
    rows = []
    for t in range(duration + 1):
        if t:
            stimulus = events.get(t-1, {})
            q = 0.
            for name, (_, alpha, beta, tau) in EMOTIONS.items():
                levels[name] *= exp(-1/tau)
                strength = stimulus.get(name, 0.)
                if not strength:
                    continue
                last, previous, count = history.get(name, (-100, 0., 0))
                count = count+1 if t-last <= 10 and strength == previous else 0
                history[name] = (t, strength, count)
                h = .2 + .8*exp(-.55*count) if habituation else 1.
                sensitivity = clamp(1+alpha*(v-BASE), .5, 1.5) if modulation else 1.
                activation = clamp(strength*sensitivity*h)
                levels[name] += (1-levels[name])*activation
                q += beta*activation
            q = clamp(q, -1., 1.)
            # Solusi eksak untuk Q konstan selama satu detik.
            up, down = ATTACK*max(q, 0), RELEASE*max(-q, 0)
            rate = up + down + RECOVERY
            target = (up + RECOVERY*BASE)/rate
            v = target + (v-target)*exp(-rate)
        rows.append(dict(t=t, V=v, Q=q if t else 0., **levels,
                         **dict(zip("P+ A+ D+ P- A- D-".split(),
                                    point(levels, 1)+point(levels, -1)))))
    return rows


def chart(runs):
    svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="960" height="440" font-family="sans-serif" fill="#193047">',
           '<rect width="100%" height="100%" fill="white"/>']
    def label(x,y,s,size=14,color="#193047"):
        svg.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{color}">{s}</text>')
    label(55,33,"Kewaspadaan selama dan setelah ancaman berulang",23)
    label(55,60,"Ancaman tiap 4 detik dari detik 4 hingga 32. Sinyal aman hanya pada kurva hijau di detik 40.")
    for i in range(5):
        y = 360-67*i
        label(18,y+5,f"{i/4:.2f}")
        svg.append(f'<path d="M60 {y}H920" stroke="{"#8396a6" if i==1 else "#e0e7ed"}"/>')
    for t in range(0,101,10):
        label(54+8.6*t,382,t)
    label(442,405,"Waktu (detik)")
    for i, ((name,rows),color) in enumerate(zip(runs.items(),["#b45e12","#7352ba","#146ac1","#008264"])):
        pts = " ".join(f'{60+8.6*r["t"]:.1f},{360-268*r["V"]:.2f}' for r in rows)
        svg.append(f'<polyline points="{pts}" fill="none" stroke="{color}" stroke-width="2.6" stroke-dasharray="{ "6 4" if i==3 else "none"}"/>')
        label([60,280,496,700][i],430,name,15,color)
    (OUT/"vigilance.svg").write_text("\n".join(svg+["</svg>"]))


if __name__ == "__main__":
    threats = {t: {"fear": .65} for t in range(4,33,4)}
    runs = {
        "B tanpa habituasi": simulate(threats, habituation=False),
        "A tanpa modulasi": simulate(threats, modulation=False),
        "B dengan habituasi": simulate(threats),
        "B + sinyal aman": simulate({**threats, 40: {"relief": .85}}),
    }
    chart(runs)
    runs["Campuran"] = simulate({4: {"fear": .8, "anger": .8, "joy": .8}})
    runs["Ancaman kontinu"] = simulate({t: {"fear": 1.} for t in range(100)})
    with (OUT/"results.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, ["scenario", *runs["Campuran"][0]])
        writer.writeheader()
        print("Skenario | puncak | V33 | V41 | V100")
        for name, rows in runs.items():
            writer.writerows(dict(scenario=name, **r) for r in rows)
            print(name, *(f"{x:.4f}" for x in [max(r["V"] for r in rows), *(rows[t]["V"] for t in (33,41,100))]))
