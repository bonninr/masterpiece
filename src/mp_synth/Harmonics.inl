// The sum of a pipe's harmonics over 64 frames, for one set of instructions.
//
// The including file says what a vector of eight floats is: MPS_FN (what goes
// before a function), V, vload, vstore, vset, vadd, vsub, vmul, vmad(a,b,c) =
// a*b+c and vmsb(a,b,c) = a*b-c.
//
// The first sixteen frames of harmonic k are e^(i k (theta + j w)): those of
// harmonic k - 1 times the fundamental's. From there on every eight frames
// follow from the sixteen before them, y[j+16] = 2 cos(8 k w) y[j+8] - y[j],
// one multiply and one subtraction for eight frames. The recursion starts
// afresh every 64 frames, so its rounding stays below -110 dB.
MPS_FN void MPS_NAME(float* out, const float* from, const float* to, const float* c8, int top, const float* firstRe,
                     const float* firstIm) {
  const V ar = vload(firstRe), ai = vload(firstIm), br = vload(firstRe + 8), bi = vload(firstIm + 8);
  V vr = ar, vi = ai, wr = br, wi = bi;
  alignas(32) static const float kPlace[8] = {0.0f / 64, 1.0f / 64, 2.0f / 64, 3.0f / 64,
                                              4.0f / 64, 5.0f / 64, 6.0f / 64, 7.0f / 64};
  const V place = vload(kPlace), eight = vset(8.0f / 64);
  for (int k = 0; k < top; ++k) {
    const float l0 = from[k], l1 = to[k];
    if (l0 == l1) {
      if (l0 != 0.0f) {
        const V a = vset(l0), c = vset(c8[k]);
        V y0 = vi, y1 = wi;
        for (int b = 0;;) {
          vstore(out + b, vmad(a, y0, vload(out + b)));
          vstore(out + b + 8, vmad(a, y1, vload(out + b + 8)));
          b += 16;
          if (b == 64) break;
          y0 = vmsb(c, y1, y0);
          y1 = vmsb(c, y0, y1);
        }
      }
    } else {
      const V d = vset(l1 - l0), c = vset(c8[k]), s = vmul(d, eight);
      V a = vmad(d, place, vset(l0));
      V y0 = vi, y1 = wi;
      for (int b = 0;;) {
        vstore(out + b, vmad(a, y0, vload(out + b)));
        a = vadd(a, s);
        vstore(out + b + 8, vmad(a, y1, vload(out + b + 8)));
        a = vadd(a, s);
        b += 16;
        if (b == 64) break;
        y0 = vmsb(c, y1, y0);
        y1 = vmsb(c, y0, y1);
      }
    }
    const V nr = vmsb(vr, ar, vmul(vi, ai)), mr = vmsb(wr, br, vmul(wi, bi));
    vi = vmad(vr, ai, vmul(vi, ar));
    wi = vmad(wr, bi, vmul(wi, br));
    vr = nr;
    wr = mr;
  }
}
