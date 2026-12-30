# Physics and signal processing with inline LaTeX and conditional dispatch

Run from the repository root with the native compiler. On Windows, replace
`tess` with `.\x64\Release\tess.exe` if needed.

```sh
tess --experimental-runtime-dispatch --trace-dispatch --run examples/fft_denoise.csec
tess --experimental-runtime-dispatch --trace-dispatch --run examples/kuramoto.csec
tess --experimental-dispatch --trace-dispatch --run examples/ising.csec
tess --experimental-dispatch --trace-dispatch --run examples/nbody.csec
tess --experimental-runtime-dispatch --trace-dispatch --run examples/cosmology.csec
```

The formulas inside `$...$` are executable. Each example supplies its own
initial conditions, time evolution and alternative implementations. The compiler
selects a declared specialization when it can establish its `requires` condition.
The FFT, Kuramoto and cosmology examples test the system size at runtime.
Replace the experimental flag with `--no-dispatch` to run the general algorithms.
The size thresholds illustrate dispatch and have not been tuned by benchmarking.

## FFT denoising

[fft_denoise.csec](fft_denoise.csec) adds seeded Gaussian white noise to two
sinusoids and reports the root mean square error before and after filtering.
Call `denoise(&mut samples, n, sigma)` on a `Tensor<Double, 1024>` to replace
its first 1–1024 real samples in place. Supply the noise standard deviation
in sample units. The clean signal is used only for generating and scoring the demo.

The unnormalized forward transform gives expected noise power $N\sigma^2$
per bin. The example zeros bins below $12N\sigma^2$, then applies the inverse
transform and divides by $N$. The multiplier 12 is a heuristic. This works
best when the signal occupies a few strong bins. Weak components can disappear,
and noise remains in retained bins.

For $N\ge64$, the specialization uses a radix-2 FFT for powers of two
and falls back to the direct DFT for other lengths. The demo exercises
the small DFT (32), fallback (96) and FFT (1024).

## [Kuramoto synchronization](kuramoto.csec)

The midpoint method advances up to 256 oscillators with evenly spaced natural
frequencies in $(-1,1)$ and initial phases separated by the golden angle.
Each step evaluates the following velocity twice with $\Delta t=0.05$.

$$
\dot\theta_i=\omega_i+\frac{K}{N}\sum_{j=1}^N\sin(\theta_j-\theta_i)
$$

For 16 oscillators, `direct` sums over all pairs. At $N\ge64$, `meanField`
computes the averages $S=\langle\sin\theta\rangle$ and
$C=\langle\cos\theta\rangle$ once per evaluation. The sine difference identity
gives the same normalized interaction $S\cos\theta_i-C\sin\theta_i$ in
linear time for the whole system. Four snapshots check every interaction
against the quadratic sum within $10^{-10}$. If you change the interaction
law, update both forms or run with `--no-dispatch`.

Compare the two 256-oscillator runs at $t=12$. The coherence
$R=\sqrt{S^2+C^2}$ stays near zero without coupling and reaches about 0.98
at $K=3$, indicating closely aligned phases.

## [Ising spins](ising.csec)

Start with all spins up on a periodic square lattice with unit coupling,
unit Boltzmann constant and zero external field. Each flip changes the energy by
$\Delta E=2s_i\sum_{j\sim i}s_j$. A positive change is accepted with
probability $\exp(-\Delta E/T)$.

The 9×9 run visits sites in row order. For even sides of at least 32,
`checkerboard` visits one color at a time and caches the probabilities for
the only positive energy changes, 4 and 8. Both colors run serially on the CPU.
Even sides keep periodic neighbors on opposite colors. Changing the energy
law may require changing the cached values too.

Compare absolute magnetization at temperatures 1.5 and 4 on the 64×64 grid.
This is a seeded snapshot after 80 sweeps. Changing the visit order changes
the random trajectory, so the general and specialized snapshots can differ.

## [Three bodies and a ring](nbody.csec)

With unit masses and $G=1$, edit `impulse` to change the pair interaction.
Each row stores $[x,y,v_x,v_y]$. The drift–kick–drift integrator uses the same
interaction for the figure eight and the rotating ring. Avoid coincident bodies
because the inverse-square force is singular.

For three bodies, `kickThree` evaluates the three pairs explicitly.
For 4 through 32 bodies, `kickPairs` applies equal and opposite impulses
from each pair once. At 32 bodies this reduces 992 evaluations to 496 per step.
Both runs check position and energy against the Newtonian model.

## [Growth of cosmic structure](cosmology.csec)

This one-dimensional model follows equal-mass sheets in a periodic unit interval
from scale factor $a=0.05$ to $a=1$. It assumes a flat matter-plus-dark-energy
background with $H_0=1$. A small sinusoidal displacement seeds two concentrations.
With comoving momentum $p=a^2\dot x$, the updates integrate

$$
H(a)=\sqrt{0.3/a^3+0.7},\qquad
\frac{dp}{da}=\frac{0.45g}{a^2H(a)},\qquad
\frac{dx}{da}=\frac{p}{a^3H(a)}.
$$

The direct field averages $d-\mathrm{sgn}(d)/2$ over all sheets with
$d=x_i-x_j$. For 64 through 256 sheets, sorting gives the same field from
the mean position and the fraction of sheets to the left, counting ties
with half weight. Insertion sort reuses the previous order, so work per step
is linear in the sheet count plus the number of inversions, quadratic at worst.

The printed density mode is the mean of $\cos(4\pi x)$. Its growth tracks
clustering. Five snapshots check every field value against direct summation
within $10^{-10}$. Those reference checks still cost quadratic time.
