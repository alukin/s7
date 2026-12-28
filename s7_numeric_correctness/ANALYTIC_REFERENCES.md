# Analytic references

Every scored nonlinear case is autonomous for the stated interval. F64 coefficients and initial states are converted to exact dyadic rationals before evaluating the reference. Physical evaluation time is the exact rational grid \(n/f_s\). The methods' runtime step size is represented in F64. A separate trace field stores the model timestamp of completed step \(n+1\), rounded to integer nanoseconds.

## Pendulum

Conservation of \(v^2/2+1-\cos q\) gives \(v^2=4(k^2-\sin^2(q/2))\) for a bottom launch with \(k=v_0/2\). For \(0<k<1\), separation with \(\sin(q/2)=k\sin\phi\) gives \(t=F(\phi\mid k^2)\). Thus \(q=2\arcsin(k\,\mathrm{sn}(t\mid k^2))\) and \(v=2k\,\mathrm{cn}(t\mid k^2)\). The initial position is zero and cn starts at one. The real sn function preserves \(|k\,\mathrm{sn}|\le k<1\). The identity \(\mathrm{cn}'=-\mathrm{sn}\,\mathrm{dn}\) gives \(v'=-2k\,\mathrm{sn}\,\mathrm{dn}=-\sin q\). The first turning time is \(K(k^2)\), and the period is \(4K(k^2)\).

For \(k>1\), separation gives \(kt=F(q/2\mid k^{-2})\). Reduce \(kt\) to \([-K,K)\) with an integer winding, take the principal inverse sine there and add \(2\pi\) per removed interval of length \(2K\). Then \(q'=2k\,\mathrm{dn}\) and \(q''=-2\,\mathrm{sn}\,\mathrm{cn}=-\sin q\) on each continued branch. The positive initial speed determines the rotational direction. For the ordinary launch, \(k=\sin(1.5/2)\) and the libration uses \(u=K(k^2)-t\), so \(v(0)=0\) and the initial acceleration is negative. The lifted bottom launch starts with \(s=0,c=1\) exactly, and the chain rule gives the stated \(s',c'\). The ordinary-angle reference is tested in the direct representation.

The Arb implementation encloses the energy offset before selecting the branch and encloses the winding before evaluating the rotation. It uses Jacobi theta ratios with \(z=u/(2K)\) under python-flint's convention. The mpmath point checks use elliptic functions directly and atan2 for rotation. The tests also integrate the time-of-flight energy integral and cross-check the first turning time. [NIST DLMF definitions](https://dlmf.nist.gov/22.2) · [NIST DLMF derivative identities](https://dlmf.nist.gov/22.13) · [mpmath elliptic functions](https://mpmath.org/doc/current/functions/elliptic.html)

## Stuart–Landau oscillator

Writing \(R=x^2+y^2\) gives \(R'=2aR-2bR^2\) and \(\phi'=\omega\), with \(R_0>0\). The reciprocal satisfies the linear equation \(U'=-2aU+2b\), so \(R=(a/b)/(1+(a/(bR_0)-1)e^{-2at})\). The initial state gives \(R(0)=R_0\) and phase zero. Taking the positive radius \(\sqrt R\) and differentiating \((\sqrt R\cos\phi,\sqrt R\sin\phi)\) recovers the Cartesian equations. All tested \(a=b>0\) keep the denominator positive for \(t\ge0\), and stored \(\omega\) equals the F64 value of \(2\pi\). The second evaluator uses the positive-exponential complex formula. For normalized storage \(R/2\), integrate input \(aR\) analytically and recover loss \(bR^2\) from the storage balance.

## Hardening Duffing oscillator

The trial form \(q=A\,\mathrm{cn}(\Omega t\mid m)\) and identity \(\mathrm{cn}''=(2m-1)\mathrm{cn}-2m\mathrm{cn}^3\) give \(\Omega^2=\alpha+\beta A^2\) and \(m=\beta A^2/(2\Omega^2)\) by equating linear and cubic coefficients. For the studied \(\alpha=\beta=1\) and \(A>0\), \(0<m<1/2\). The real solution starts at \(q=A,v=0\) and \(v=-A\Omega\,\mathrm{sn}\,\mathrm{dn}\). Its period is \(4K(m)/\Omega\), with first downward zero at \(K(m)/\Omega\). The cross-check differentiates cn at high precision. [NIST DLMF differential equations](https://dlmf.nist.gov/22.13)

## Logistic growth

For \(x>0\), \(u=1/x\) gives \(u'=-r(u-1)\), hence \(x=1/(1+(1/x_0-1)e^{-rt})\). The denominator is positive for \(r>0,\ t\ge0,\ x_0>0\). Substitution gives \(x'=rx(1-x)\) and \(x(0)=x_0\). For \(x_0=1\) the trajectory is constant. Otherwise it approaches one monotonically. The second evaluator uses the odds form with \(e^{rt}\).

## Error claims

Arb evaluates the analytic reference on every publication of each complete scored run. The matrix reports F64 reductions of the resulting 160-bit ball midpoints. Selected certificates instead enclose the maximum using lower and upper endpoints at every sample. Exact rational endpoint operations preserve inclusion during the absolute-error reduction. Precision can increase to 256 or 384 bits. Selected pendulum records also certify sampled odd-π band changes of the stored and reference trajectories. The certificate scope is the physical grid and named sampled observable. Interpolated zero-crossing times, between-sample extrema, timing and physical-device claims require separate bounds. [FLINT ball arithmetic](https://flintlib.org/doc/using.html) · [python-flint interval endpoints](https://python-flint.readthedocs.io/en/stable/arb.html)
