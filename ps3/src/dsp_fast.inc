// ---------------------------------------------------------------------------
// The mixer's inner loops for the Cell: a division is some seventy cycles there, and a number read back right after it
// was written some fifty. Bit for bit what resample_one and mix_one above give; those still do what is rare.

enum { kRun = 2048 };

// Whether the next `want` samples are there without the source running out
bool runs_on(const Decoder& d, const Voice& v, uint32_t want)
{
	if (d.ended || want > kRun)
		return false;
	if (v.sourceType == kDirectPcm)
		return v.base && (v.endPosition >> 16) && (d.remaining == 0xFFFFFFFFu || d.remaining >= want);
	if (v.sourceType != 9 && v.sourceType != 5 && v.sourceType != 8 && v.sourceType != 16)
		return false;
	return (v.looping && v.loopStart < v.endPosition) || (d.idx <= v.endPosition && v.endPosition - d.idx >= want);
}

// `want` samples as that many calls of pull give them
void pull_run(Decoder& d, const Voice& v, int16_t* out, uint32_t want)
{
	uint32_t have = 0;
	if (v.sourceType == kDirectPcm) {
		const uint32_t ring = v.endPosition >> 16;
		const int16_t* from = (const int16_t*)(uintptr_t)v.base;
		uint32_t i          = d.idx;
		if (d.remaining != 0xFFFFFFFFu)
			d.remaining -= want;
		for (; have < want; have++) {
			if (i >= ring)
				i = 0;
			out[have] = from[i++];
		}
		d.idx = i;
		return;
	}
	while (have < want) {
		const uint32_t i = d.idx;
		if (i >= v.endPosition) { // round the loop
			out[have++] = (int16_t)pull(d, v);
			continue;
		}
		uint32_t m = v.endPosition - i;
		if (m > want - have)
			m = want - have;
		int16_t* o = out + have;
		if (v.sourceType == 8 || v.sourceType == 16) {
			for (uint32_t k = 0; k < m; k++) {
				o[k] = (int16_t)decode_at(d, v);
				d.idx++;
			}
			have += m;
			continue;
		}
		const uint32_t fbytes = v.sourceType;
		uint32_t k            = i & 15;
		if (m > 16 - k)
			m = 16 - k;
		const uint8_t* p = aram(v.base + (i >> 4) * fbytes);
		if (!p) {
			for (uint32_t j = 0; j < m; j++)
				o[j] = 0;
		} else {
			const int scale  = p[0] >> 4;
			const int32_t c0 = g.coef[p[0] & 0xF][0], c1 = g.coef[p[0] & 0xF][1];
			int32_t h1 = d.h1, h2 = d.h2;
			for (uint32_t j = 0; j < m; j++, k++) {
				int r;
				if (fbytes == 9) {
					r = (k & 1) ? (p[1 + (k >> 1)] & 0xF) : (p[1 + (k >> 1)] >> 4);
					r = (r ^ 8) - 8;
				} else {
					r = (p[1 + (k >> 2)] >> (6 - 2 * (k & 3))) & 3;
					r = ((r ^ 2) - 2) * 4;
				}
				int32_t s = ((int32_t)(r << scale) << 11) + c0 * h1 + c1 * h2;
				s         = sat16(s >> 11);
				h2        = h1;
				h1        = s;
				o[j]      = (int16_t)s;
			}
			d.h1 = h1;
			d.h2 = h2;
		}
		d.idx = i + m;
		have += m;
	}
}

void between_one(const int16_t* in, uint32_t at, uint32_t step, int32_t* out, int n)
{
	for (int k = 0; k < n; k++, at += step) {
		const int16_t* w = in + (at >> 16);
		const int16_t* c = &g.res[((at & 0xFFFF) >> 10) * 4];
		out[k]           = (c[0] * w[0] + c[1] * w[1] + c[2] * w[2] + c[3] * w[3]) >> 15;
	}
}

// The volume at each sample, cur + (tgt - cur) * (k + 1) / n
void ramp(int32_t* vol, int n, int32_t cur, int32_t tgt)
{
	const int32_t d = tgt - cur, a = d < 0 ? -d : d, q = a / n, r = a - q * n;
	int32_t e = 0, at = 0;
	for (int k = 0; k < n; k++) {
		at += q;
		e += r;
		if (e >= n) {
			e -= n;
			at++;
		}
		vol[k] = d < 0 ? cur - at : cur + at;
	}
}

alignas(16) int16_t gNarrow[kMaxN]; // the voice's samples, when they all fit
bool gFits;

#ifdef __ALTIVEC__
} // namespace
#include <altivec.h>
namespace {
typedef __vector signed short VS;
typedef __vector signed int VI;
bool gEight;

void between_four(const int16_t* in, uint32_t at, uint32_t step, int32_t* out, int n)
{
	const VI zero                 = vec_splat_s32(0);
	const __vector unsigned int by = vec_splat_u32(15);
	int k                         = 0;
	for (; k + 4 <= n; k += 4) {
		VI m[4];
#define ONE(j)                                                                                                      \
	{                                                                                                               \
		const short* w = in + (at >> 16);                                                                           \
		const short* c = &g.res[((at & 0xFFFF) >> 10) * 4];                                                         \
		const VS wv    = vec_perm(vec_ld(0, w), vec_ld(7, w), vec_lvsl(0, w));                                      \
		const VS cv    = vec_perm(vec_ld(0, c), vec_ld(7, c), vec_lvsl(0, c));                                      \
		m[j]           = vec_msum(wv, cv, zero);                                                                    \
		at += step;                                                                                                 \
	}
		ONE(0) ONE(1) ONE(2) ONE(3)
#undef ONE
		const VI a = vec_mergeh(m[0], m[2]), b = vec_mergeh(m[1], m[3]);
		vec_st(vec_sra(vec_add(vec_mergeh(a, b), vec_mergel(a, b)), by), 0, (int*)(out + k));
	}
	if (k < n)
		between_one(in, at, step, out + k, n - k);
}

// samples and volumes of sixteen bits: eight at a time
void mix_eight(int32_t* bus, const int16_t* src, const int16_t* vol, bool same, int n, int shift)
{
	alignas(16) const unsigned int by[4] = { (unsigned)shift, (unsigned)shift, (unsigned)shift, (unsigned)shift };
	const __vector unsigned int s       = vec_ld(0, by);
	VS v                                = vec_ld(0, vol);
	for (int k = 0; k < n; k += 8) {
		if (!same)
			v = vec_ld(0, vol + k);
		const VS x  = vec_ld(0, src + k);
		const VI ev = vec_mule(x, v), od = vec_mulo(x, v);
		int* const to = (int*)(bus + k);
		vec_st(vec_add(vec_ld(0, to), vec_sra(vec_mergeh(ev, od), s)), 0, to);
		vec_st(vec_add(vec_ld(16, to), vec_sra(vec_mergel(ev, od), s)), 16, to);
	}
}

bool narrow_eight(const int32_t* src, int16_t* to, int n)
{
	VI bad = vec_splat_s32(0);
	for (int k = 0; k < n; k += 8) {
		const VI a = vec_ld(0, (const int*)(src + k)), b = vec_ld(16, (const int*)(src + k));
		const VS p = vec_packs(a, b);
		bad        = vec_or(bad, vec_or(vec_xor(vec_unpackh(p), a), vec_xor(vec_unpackl(p), b)));
		vec_st(p, 0, (short*)(to + k));
	}
	return vec_all_eq(bad, vec_splat_s32(0));
}
#endif

int resample(Decoder& d, const Voice& v, int32_t* out, int n)
{
	const uint32_t step  = (uint32_t)v.ratio << 4; // Q12 -> Q16
	const uint64_t total = d.frac + (uint64_t)step * n;
	const uint32_t want  = (uint32_t)(total >> 16);
	if (!runs_on(d, v, want))
		return resample_one(d, v, out, n);
	alignas(16) int16_t in[kRun + 16];
	for (int k = 0; k < 4; k++)
		in[k] = d.win[k];
	pull_run(d, v, in + 4, want);
#ifdef __ALTIVEC__
	if (gEight)
		between_four(in, d.frac, step, out, n);
	else
#endif
		between_one(in, d.frac, step, out, n);
	d.frac = (uint32_t)(total & 0xFFFF);
	for (int k = 0; k < 4; k++)
		d.win[k] = in[want + k];
	return n;
}

// Before a voice's sends: its samples in sixteen bits, if they are
void begin_mix(const int32_t* src, int n)
{
	gFits = false;
#ifdef __ALTIVEC__
	if (gEight && !(n & 7) && !((uintptr_t)src & 15))
		gFits = narrow_eight(src, gNarrow, n);
#endif
}

void mix_slot(int32_t* bus, const int32_t* src, int n, int32_t cur, int32_t tgt, int shift)
{
	if (cur == 0 && tgt == 0)
		return;
	if (cur == tgt) {
#ifdef __ALTIVEC__
		if (gFits && cur == (int16_t)cur) {
			alignas(16) const int16_t vol[8] = { (int16_t)cur, (int16_t)cur, (int16_t)cur, (int16_t)cur,
				                                 (int16_t)cur, (int16_t)cur, (int16_t)cur, (int16_t)cur };
			mix_eight(bus, gNarrow, vol, true, n, shift);
			return;
		}
#endif
		for (int k = 0; k < n; k++)
			bus[k] += (int32_t)(((int64_t)src[k] * cur) >> shift);
		return;
	}
	alignas(16) int32_t vol[kMaxN];
	ramp(vol, n, cur, tgt);
#ifdef __ALTIVEC__
	if (gFits && cur == (int16_t)cur && tgt == (int16_t)tgt) {
		alignas(16) int16_t narrow[kMaxN];
		if (narrow_eight(vol, narrow, n)) {
			mix_eight(bus, gNarrow, narrow, false, n, shift);
			return;
		}
	}
#endif
	for (int k = 0; k < n; k++)
		bus[k] += (int32_t)(((int64_t)src[k] * vol[k]) >> shift);
}

#ifdef __ALTIVEC__
} // namespace
extern "C" void port_log(const char* fmt, ...);
namespace {
// Once, with the game's own table: eight at a time against one at a time
void check_eight()
{
	static bool checked;
	if (checked)
		return;
	checked = true;
	alignas(16) static int32_t src[88], a[88], b[88], x[88], y[88];
	static int16_t in[2048];
	uint32_t seed = 12345, wrong = 0;
	auto next     = [&seed] { seed = seed * 1103515245u + 12345u; return seed >> 8; };
	for (int i = 0; i < 2048; i++)
		in[i] = (int16_t)next();
	for (int round = 0; round < 200; round++) {
		const uint32_t at = next() & 0xFFFF, step = next() % 0x60000;
		gEight = true;
		for (int o = 0; o < 8; o++) {
			between_four(in + o, at, step, x, 80);
			between_one(in + o, at, step, y, 80);
			wrong += memcmp(x, y, 320) != 0;
		}
		const int32_t cur = (int16_t)next(), tgt = round & 1 ? cur : (int16_t)next();
		for (int k = 0; k < 80; k++) {
			src[k] = round % 5 == 4 ? (int32_t)(next() & 0x3FFFF) - 0x20000 : (int16_t)next();
			a[k] = b[k] = (int32_t)next();
		}
		begin_mix(src, 80);
		mix_slot(a, src, 80, cur, tgt, round & 2 ? 13 : 15);
		mix_one(b, src, 80, cur, tgt, round & 2 ? 13 : 15);
		wrong += memcmp(a, b, 320) != 0;
	}
	gEight = !wrong;
	port_log("[audio] eight at a time %s\n", wrong ? "is not the same: one at a time" : "is the same");
}
#endif
