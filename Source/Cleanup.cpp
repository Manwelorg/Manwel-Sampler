#include "Cleanup.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <vector>

namespace ms {

static std::atomic<int> gMode{(int)CleanMode::All};
void setCleanMode(CleanMode m) { gMode.store((int)m); }
CleanMode cleanMode() { return (CleanMode)gMode.load(); }

namespace {

std::vector<float> mono(const juce::AudioBuffer<float>& b) {
  std::vector<float> m((size_t)b.getNumSamples(), 0.0f);
  const float k = 1.0f / (float)juce::jmax(1, b.getNumChannels());
  for (int c = 0; c < b.getNumChannels(); ++c) {
    const float* p = b.getReadPointer(c);
    for (int i = 0; i < b.getNumSamples(); ++i) m[(size_t)i] += p[i] * k;
  }
  return m;
}

double rms(const float* x, int n) {
  if (n <= 0) return 0.0;
  double s = 0;
  for (int i = 0; i < n; ++i) s += (double)x[i] * x[i];
  return std::sqrt(s / n);
}

// The quietest stretch of the recording before `limit`: the background alone.
// For a note recorded by the sampler it is the silence before the key.
std::pair<int, int> quietest(const std::vector<float>& m, int limit, int len) {
  limit = juce::jmin(limit, (int)m.size());
  if (limit < len) return {0, 0};
  std::vector<double> cs(m.size() + 1, 0.0);
  for (size_t i = 0; i < m.size(); ++i) cs[i + 1] = cs[i] + (double)m[i] * m[i];
  double best = 1e300;
  int at = 0;
  const int hop = juce::jmax(1, len / 4);
  for (int s = 0; s + len <= limit; s += hop) {
    const double e = cs[(size_t)(s + len)] - cs[(size_t)s];
    if (e < best) { best = e; at = s; }
  }
  return {at, at + len};
}

}  // namespace

// A held note repeats itself wave after wave, so the difference between the
// sound and the sound one wave earlier stays small and even. Where a piece
// went missing, the waves after it no longer line up with those before, and
// that difference jumps for about one wave: found even under hiss. Returns
// the spans where it does.
static std::vector<std::pair<int, int>> periodicBreaks(const std::vector<float>& m, double sr, int start, int end,
                                                         double f0, double noise) {
  std::vector<std::pair<int, int>> out;
  // only while the key is held: the attack and the release change wave by wave by nature
  const int n = end > start ? juce::jmin((int)m.size(), end) : (int)m.size();
  int P = (int)std::round(sr / f0);
  if (P < 8 || start + (int)(0.35 * sr) + 4 * P >= n) return out;
  // the exact wave length, from the note itself
  {
    const int a = start + (int)(0.06 * sr), len = juce::jmin((int)(0.2 * sr), n - a - 2 * P);
    double best = -1e300;
    int bestP = P;
    for (int q = (int)(P * 0.96); q <= (int)(P * 1.04) + 1; ++q) {
      double c = 0;
      for (int i = a; i < a + len; ++i) c += (double)m[(size_t)i] * m[(size_t)(i - q)];
      if (c > best) { best = c; bestP = q; }
    }
    P = bestP;
  }
  const int W = juce::jmax(64, P);
  const int step = juce::jmax(8, W / 4);
  // the difference from one wave earlier, as a level every `step` samples
  std::vector<double> R, S;
  std::vector<int> at;
  for (int i = start + (int)(0.08 * sr) + P; i + W < n - P; i += step) {
    double e = 0, q = 0;
    for (int k = i; k < i + W; ++k) {
      const double d = (double)m[(size_t)k] - m[(size_t)(k - P)];
      e += d * d;
      q += (double)m[(size_t)k] * m[(size_t)k];
    }
    R.push_back(std::sqrt(e / W));
    S.push_back(std::sqrt(q / W));
    at.push_back(i);
  }
  if (R.size() < 16) return out;
  // against its usual level around it (a running median: vibrato and decay move slowly)
  const int half = juce::jmax(8, (int)(0.15 * sr / step));
  const double floorLevel = noise * 1.414 * 2.5;
  std::vector<double> win;
  for (size_t k = 0; k < R.size(); ++k) {
    const size_t a = k > (size_t)half ? k - half : 0, b = juce::jmin(R.size(), k + half + 1);
    win.assign(R.begin() + (long)a, R.begin() + (long)b);
    // against the usual level, high end (vibrato swings it), and against the
    // note's own loudness: vibrato moves the waves by a few percent of it, a
    // missed piece by about all of it
    const size_t q90 = win.size() * 9 / 10;
    std::nth_element(win.begin(), win.begin() + (long)q90, win.end());
    const double usual = win[q90];
    if (R[k] > 3.0 * usual && R[k] > 0.35 * S[k] && R[k] > floorLevel) {
      // the break is where the burst begins: one window's worth earlier at most
      const int from = juce::jmax(start, at[k] - step);
      if (!out.empty() && from <= out.back().second) out.back().second = juce::jmax(out.back().second, at[k] + step);
      else out.push_back({from, at[k] + step});
    }
  }
  // each burst spans about a wave after the break: the repair covers the break
  // and that wave, blending the old waves into the new
  for (auto& o : out) o.second = juce::jmin(n, juce::jmax(o.second, o.first + 2 * P));
  return out;
}

std::vector<std::pair<int, int>> findHitches(const juce::AudioBuffer<float>& rec, double sr, int start, bool drums,
                                             double f0, int end) {
  std::vector<std::pair<int, int>> spans;
  const int n = rec.getNumSamples();
  if (n < 64) return spans;
  const auto m = mono(rec);
  const int pre = juce::jmax(0, start - (int)(0.02 * sr));
  double peak = 0;
  for (auto v : m) peak = juce::jmax(peak, (double)std::abs(v));
  const double noise = pre > 256 ? rms(m.data(), pre) : peak * 1e-4;
  const int from = juce::jmax(2, start);

  // 1. digital silence inside the sound: samples the computer never delivered
  {
    const int minRun = 8, look = (int)(0.01 * sr);
    int i = from;
    while (i < n) {
      if (std::abs(m[(size_t)i]) < 1e-7f) {
        int j = i;
        while (j < n && std::abs(m[(size_t)j]) < 1e-7f) ++j;
        if (j - i >= minRun && j < n) {
          const double before = rms(m.data() + juce::jmax(0, i - look), juce::jmin(look, i));
          const double after = rms(m.data() + j, juce::jmin(look, n - j));
          if (before > noise * 6 && after > noise * 6) spans.push_back({i, j});
        }
        i = j;
      } else {
        ++i;
      }
    }
  }

  // 2. a jump in the waveform: the sound skipping ahead where a piece went
  // missing. Found as a second difference far larger than the sound's own
  // around it. Not for drums: a hit is one big jump by nature.
  if (!drums) {
    std::vector<double> e((size_t)n, 0.0), cs((size_t)n + 1, 0.0);
    for (int i = 2; i < n; ++i) e[(size_t)i] = (double)m[(size_t)i] - 2.0 * m[(size_t)i - 1] + m[(size_t)i - 2];
    for (int i = 0; i < n; ++i) cs[(size_t)i + 1] = cs[(size_t)i] + e[(size_t)i] * e[(size_t)i];
    double noiseE = 0;
    if (pre > 256) noiseE = std::sqrt((cs[(size_t)pre] - cs[2]) / (pre - 2));
    const int W = 512, C = 6;
    const int onsetEnd = start + (int)(0.03 * sr);
    std::vector<int> hits;
    for (int i = juce::jmax(onsetEnd, W + 2); i < n - W; ++i) {
      const double a = std::abs(e[(size_t)i]);
      if (a < noiseE * 30 || a < peak * 0.004) continue;
      const double around = (cs[(size_t)(i + W)] - cs[(size_t)(i - W)]) - (cs[(size_t)(i + C)] - cs[(size_t)(i - C)]);
      const double local = std::sqrt(juce::jmax(0.0, around) / (2 * W - 2 * C));
      if (a > 12.0 * local) hits.push_back(i);
    }
    const int join = (int)(0.002 * sr), pad = (int)(0.001 * sr);
    for (size_t k = 0; k < hits.size();) {
      int a = hits[k], b = hits[k] + 1;
      size_t j = k + 1;
      while (j < hits.size() && hits[j] - b <= join) b = hits[j++] + 1;
      spans.push_back({juce::jmax(0, a - pad), juce::jmin(n, b + pad)});
      k = j;
    }
  }

  juce::ignoreUnused(f0, end);

  // together, in order, overlaps joined
  std::sort(spans.begin(), spans.end());
  std::vector<std::pair<int, int>> out;
  for (const auto& s : spans) {
    if (!out.empty() && s.first <= out.back().second + (int)(0.001 * sr)) out.back().second = juce::jmax(out.back().second, s.second);
    else out.push_back(s);
  }
  return out;
}

namespace {

// Fill [a, b) with the waveform a whole number of periods earlier (or later,
// at the very start), its level eased from the sound before to the sound
// after, and blended in at both edges.
void repair(juce::AudioBuffer<float>& rec, int a, int b, int period, int start) {
  const int n = rec.getNumSamples();
  const int len = b - a;
  if (len <= 0) return;
  const int xf = juce::jmax(4, juce::jmin(64, len / 3));
  int D = period * (int)std::ceil((double)(len + 2 * xf) / period);
  bool fromAfter = false;
  if (a - D - period < juce::jmax(0, start - period)) {
    if (b + D + period >= n) return;   // nothing clean either side to copy from
    fromAfter = true;
  }
  const int sign = fromAfter ? 1 : -1;
  for (int c = 0; c < rec.getNumChannels(); ++c) {
    float* x = rec.getWritePointer(c);
    auto level = [&](int from, int count) { return rms(x + juce::jlimit(0, n - 1, from), juce::jmin(count, n - juce::jlimit(0, n - 1, from))); };
    const int P = juce::jmax(16, period);
    const double t0 = level(a - P, P), s0 = level(a + sign * D, P);
    const double t1 = level(b, P), s1 = level(b - P + sign * D, P);
    const double g0 = juce::jlimit(0.25, 4.0, s0 > 1e-9 ? t0 / s0 : 1.0);
    const double g1 = juce::jlimit(0.25, 4.0, s1 > 1e-9 ? t1 / s1 : 1.0);
    std::vector<float> fill((size_t)len);
    for (int i = 0; i < len; ++i) {
      const double t = len > 1 ? (double)i / (len - 1) : 0.0;
      fill[(size_t)i] = (float)(x[a + i + sign * D] * (g0 + (g1 - g0) * t));
    }
    // in quickly before the break, and out slowly over the rest of the span:
    // after a missed piece the waves arrive shifted, and the slow blend joins
    // the old waves to the shifted ones without a click
    const int out = juce::jmax(xf, len / 2);
    for (int i = 0; i < len; ++i) {
      double w = 1.0;
      if (i < xf) w = (double)(i + 1) / (xf + 1);
      else if (i >= len - out) w = (double)(len - i) / (out + 1);
      x[a + i] = (float)(x[a + i] * (1.0 - w) + fill[(size_t)i] * w);
    }
  }
}

// Background noise taken out: the spectrum of the quiet stretch is the
// noise's fingerprint, and each moment keeps of each frequency only what
// rises above it (spectral gating, with a floor so nothing sounds hollow).
double denoise(juce::AudioBuffer<float>& rec, double sr, int quietFrom, int quietTo) {
  const int order = 11, N = 1 << order, H = N / 4;
  const int n = rec.getNumSamples();
  if (quietTo - quietFrom < N + 2 * H || n < N) return 0.0;
  juce::dsp::FFT fft(order);
  std::vector<float> win((size_t)N);
  for (int k = 0; k < N; ++k) win[(size_t)k] = 0.5f - 0.5f * std::cos(2.0f * juce::MathConstants<float>::pi * (float)k / (float)N);
  const int bins = N / 2 + 1;
  const double before = [&] { auto m = mono(rec); return rms(m.data() + quietFrom, quietTo - quietFrom); }();
  for (int c = 0; c < rec.getNumChannels(); ++c) {
    float* x = rec.getWritePointer(c);
    // the fingerprint
    std::vector<double> noisePow((size_t)bins, 0.0);
    std::vector<float> buf((size_t)(2 * N));
    int frames = 0;
    for (int s = quietFrom; s + N <= quietTo; s += H) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      for (int k = 0; k < N; ++k) buf[(size_t)k] = x[s + k] * win[(size_t)k];
      fft.performRealOnlyForwardTransform(buf.data(), true);
      for (int b = 0; b < bins; ++b) {
        const double re = buf[(size_t)(2 * b)], im = buf[(size_t)(2 * b + 1)];
        noisePow[(size_t)b] += re * re + im * im;
      }
      ++frames;
    }
    if (frames == 0) continue;
    for (auto& p : noisePow) p /= frames;
    // gate, frame by frame, and overlap-add
    const int padded = n + 2 * N;
    std::vector<float> in((size_t)padded, 0.0f), out((size_t)padded, 0.0f);
    std::copy(x, x + n, in.begin() + N);
    std::vector<double> prevGain((size_t)bins, 1.0);
    const double alpha = 2.0, floorGain = 0.12;
    for (int s = 0; s + N <= padded; s += H) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      for (int k = 0; k < N; ++k) buf[(size_t)k] = in[(size_t)(s + k)] * win[(size_t)k];
      fft.performRealOnlyForwardTransform(buf.data(), true);
      std::vector<double> g((size_t)bins);
      for (int b = 0; b < bins; ++b) {
        const double re = buf[(size_t)(2 * b)], im = buf[(size_t)(2 * b + 1)];
        const double p = re * re + im * im + 1e-20;
        g[(size_t)b] = juce::jmax(floorGain, std::sqrt(juce::jmax(0.0, 1.0 - alpha * noisePow[(size_t)b] / p)));
      }
      for (int b = 0; b < bins; ++b) {
        // smoothed over neighbouring frequencies and over time: no warbling
        const double nb = (g[(size_t)juce::jmax(0, b - 1)] + 2 * g[(size_t)b] + g[(size_t)juce::jmin(bins - 1, b + 1)]) / 4.0;
        const double gs = 0.6 * nb + 0.4 * prevGain[(size_t)b];
        prevGain[(size_t)b] = gs;
        buf[(size_t)(2 * b)] = (float)(buf[(size_t)(2 * b)] * gs);
        buf[(size_t)(2 * b + 1)] = (float)(buf[(size_t)(2 * b + 1)] * gs);
      }
      fft.performRealOnlyInverseTransform(buf.data());
      for (int k = 0; k < N; ++k) out[(size_t)(s + k)] += buf[(size_t)k] * win[(size_t)k] / 1.5f;
    }
    std::copy(out.begin() + N, out.begin() + N + n, x);
  }
  const double after = [&] { auto m = mono(rec); return rms(m.data() + quietFrom, quietTo - quietFrom); }();
  return before > 1e-12 && after > 1e-12 ? 20.0 * std::log10(before / after) : 0.0;
}

// Where waves stopped lining up (a piece of the sound went missing), put back
// the part of a wave that brings the waves after the gap into line again: the
// wave before the gap continues for `s` samples and joins the sound after it
// where they match, blended over a few samples. The note grows by `s` (less
// than one wave). Returns the samples added before `end`.
int realign(juce::AudioBuffer<float>& rec, double sr, int start, int& end, double f0, double noise, int& count) {
  auto m = mono(rec);
  const auto breaks = periodicBreaks(m, sr, start, end, f0, noise);
  if (breaks.empty()) return 0;
  int added = 0;
  // from the last to the first, so the earlier positions stay where they are
  for (auto it = breaks.rbegin(); it != breaks.rend(); ++it) {
    m = mono(rec);
    const int n = (int)m.size();
    int P = (int)std::round(sr / f0);
    if (P < 8) continue;
    // the exact place the old waves end: the first moment the sound stops
    // matching itself one wave earlier
    const int scanFrom = juce::jmax(start + 2 * P, it->first - P), scanTo = juce::jmin(n - 3 * P, it->second);
    if (scanTo <= scanFrom) continue;
    double level = 0;
    for (int i = scanFrom - P; i < scanFrom; ++i) level += (double)m[(size_t)i] * m[(size_t)i];
    level /= P;
    int s0 = -1;
    {
      const int L = 8;
      double acc = 0;
      for (int i = scanFrom; i < scanTo; ++i) {
        const double d = (double)m[(size_t)i] - m[(size_t)(i - P)];
        acc += d * d;
        if (i - scanFrom >= L) {
          const double o = (double)m[(size_t)(i - L)] - m[(size_t)(i - L - P)];
          acc -= o * o;
        }
        if (i - scanFrom >= L && acc / L > 0.1 * level) { s0 = i - L; break; }
      }
    }
    if (s0 < 0) continue;
    // cut there, and find how much of the old wave to put back so the sound
    // after the gap carries on in line with it
    const int jStep = juce::jmax(1, P / 96);
    double best = 1e300;
    int bestC = -1, bestS = 0;
    for (int cc = juce::jmax(scanFrom, s0 - 4); cc <= juce::jmin(scanTo, s0 + 4); ++cc)
      for (int ss = 0; ss < P; ++ss) {
        double e = 0, q = 0;
        for (int j = 0; j < P; j += jStep) {
          // the old wave, carried on: it repeats its last full wave before the cut
          const double a = m[(size_t)(cc - P + (ss + j) % P)], b = m[(size_t)(cc + j)];
          e += (a - b) * (a - b);
          q += b * b;
        }
        const double cost = e / (q + 1e-12);
        if (cost < best) { best = cost; bestC = cc; bestS = ss; }
      }
    if (juce::SystemStats::getEnvironmentVariable("MS_CLEAN_VERIFY", {}).isNotEmpty())
      std::fprintf(stderr, "  break span %d-%d: cut %d, put back %d of %d, join cost %.3f\n", it->first, it->second, bestC, bestS, P, best);
    if (bestC < 0 || best > 0.5) continue;   // no good join: leave it as recorded
    const int cpos = bestC, sIns = bestS, xf = juce::jmin(juce::jmax(16, P / 4), 96);
    juce::AudioBuffer<float> out(rec.getNumChannels(), n + sIns);
    for (int ch = 0; ch < rec.getNumChannels(); ++ch) {
      const float* x = rec.getReadPointer(ch);
      float* y = out.getWritePointer(ch);
      std::copy(x, x + cpos, y);
      for (int j = 0; j < sIns; ++j) y[cpos + j] = x[cpos - P + j];          // the old wave carries on
      for (int j = 0; j < n - cpos; ++j) y[cpos + sIns + j] = x[cpos + j];  // then the sound after the gap
      for (int j = 0; j < xf && cpos + j < n; ++j) {                        // joined where they match
        const float w = (float)(j + 1) / (float)(xf + 1);
        y[cpos + sIns + j] = x[cpos - P + (sIns + j) % P] * (1.0f - w) + x[cpos + j] * w;
      }
    }
    rec = out;
    if (cpos < end) { end += sIns; added += sIns; }
    ++count;
  }
  return added;
}

}  // namespace

void cleanTake(juce::AudioBuffer<float>& rec, double sr, int start, int note, bool drums, CleanMode mode,
               CleanReport& report, int& end, bool mayGrow) {
  if (mode == CleanMode::Off || rec.getNumSamples() < 64) return;
  ++report.takes;
  int realigned = 0;
  if (!drums && mayGrow) {
    const auto m0 = mono(rec);
    const int pre = juce::jmax(0, start - (int)(0.02 * sr));
    const double noise = pre > 256 ? rms(m0.data(), pre) : 0.0;
    const double f = 440.0 * std::pow(2.0, (note - 69) / 12.0);
    realign(rec, sr, start, end, f, noise, realigned);
  }
  const double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0);
  auto spans = findHitches(rec, sr, start, drums, drums ? 0.0 : f0, end);
  if (!drums && !mayGrow) {
    // a sample inside a SoundFont keeps its length (its loop points depend on
    // it): breaks are blended over in place instead
    const auto m = mono(rec);
    const int pre = juce::jmax(0, start - (int)(0.02 * sr));
    const auto br = periodicBreaks(m, sr, start, end, f0, pre > 256 ? rms(m.data(), pre) : 0.0);
    spans.insert(spans.end(), br.begin(), br.end());
    std::sort(spans.begin(), spans.end());
    std::vector<std::pair<int, int>> merged;   // a click and a break at one spot are one hitch
    for (const auto& sp : spans) {
      if (!merged.empty() && sp.first <= merged.back().second) merged.back().second = juce::jmax(merged.back().second, sp.second);
      else merged.push_back(sp);
    }
    spans = merged;
  }
  int period = drums ? 0 : (int)std::round(sr / f0);
  if (period < 16) period = drums ? 256 : period * (int)std::ceil(16.0 / juce::jmax(1, period));
  for (const auto& s : spans) {
    if (s.second - s.first > (int)(0.04 * sr)) ++report.longGaps;
    repair(rec, s.first, s.second, period, start);
  }
  report.hitches += (int)spans.size() + realigned;
  if (!spans.empty() || realigned > 0) ++report.notes;
  if ((!spans.empty() || realigned > 0) && juce::SystemStats::getEnvironmentVariable("MS_CLEAN_VERIFY", {}).isNotEmpty()) {
    // test: what the detector still finds after the repairs
    const auto left = findHitches(rec, sr, start, drums, drums ? 0.0 : f0, end);
    const auto m1 = mono(rec);
    const auto br = periodicBreaks(m1, sr, start, end, f0, 0.0);
    std::fprintf(stderr, "verify note %d: %d clicks + %d breaks repaired; still found: %d clicks, %d breaks\n", note,
                 (int)spans.size(), realigned, (int)left.size(), (int)br.size());
    for (const auto& x : br) std::fprintf(stderr, "  still: %d-%d\n", x.first, x.second);
  }
  if (mode == CleanMode::All) {
    const auto m = mono(rec);
    const int limit = start > 0 ? start - (int)(0.02 * sr) : rec.getNumSamples();
    const auto q = quietest(m, limit, juce::jmin((int)(0.25 * sr), juce::jmax(0, limit)));
    double peak = 0;
    for (auto v : m) peak = juce::jmax(peak, (double)std::abs(v));
    // only with a stretch quiet enough to be the background alone
    if (q.second > q.first && rms(m.data() + q.first, q.second - q.first) < peak * 0.05)
      report.noiseCutDb += denoise(rec, sr, q.first, q.second);
  }
}

}  // namespace ms

// ------------------------------------------------------------------ files the player chooses
#include <juce_audio_formats/juce_audio_formats.h>

namespace ms {

namespace {

uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

// The chunk `tag` inside a LIST of type `list` of a RIFF file: offset and size of its data.
bool findChunk(const juce::MemoryBlock& f, const char* list, const char* tag, size_t& at, size_t& size) {
  const auto* d = static_cast<const uint8_t*>(f.getData());
  const size_t n = f.getSize();
  if (n < 12 || std::memcmp(d, "RIFF", 4) != 0) return false;
  size_t i = 12;
  while (i + 8 <= n) {
    const uint32_t len = rd32(d + i + 4);
    if (std::memcmp(d + i, "LIST", 4) == 0 && i + 12 <= n && std::memcmp(d + i + 8, list, 4) == 0) {
      size_t j = i + 12;
      const size_t e = juce::jmin(n, i + 8 + (size_t)len);
      while (j + 8 <= e) {
        const uint32_t l2 = rd32(d + j + 4);
        if (std::memcmp(d + j, tag, 4) == 0) { at = j + 8; size = juce::jmin((size_t)l2, n - at); return true; }
        j += 8 + l2 + (l2 & 1);
      }
    }
    i += 8 + len + (len & 1);
  }
  return false;
}

juce::String cleanSoundFont(const juce::File& in, const juce::File& out, CleanMode mode) {
  juce::MemoryBlock data;
  if (!in.loadFileAsData(data)) return in.getFileName() + ": could not be read";
  size_t smplAt = 0, smplSize = 0, shdrAt = 0, shdrSize = 0, sm24At = 0, sm24Size = 0;
  if (!findChunk(data, "sdta", "smpl", smplAt, smplSize) || !findChunk(data, "pdta", "shdr", shdrAt, shdrSize))
    return in.getFileName() + ": not a SoundFont this can clean";
  const bool has24 = findChunk(data, "sdta", "sm24", sm24At, sm24Size);
  auto* d = static_cast<uint8_t*>(data.getData());
  const size_t frames = smplSize / 2;
  CleanReport rep;
  const int headers = (int)(shdrSize / 46);
  for (int h = 0; h + 1 < headers; ++h) {   // the last is the terminator
    const uint8_t* sh = d + shdrAt + (size_t)h * 46;
    const uint32_t s0 = rd32(sh + 20), s1 = rd32(sh + 24), rate = rd32(sh + 36);
    const int pitch = sh[40];
    const uint16_t type = rd16(sh + 44);
    if (type & 0x8000) continue;               // a sample in ROM: none here
    if (s1 <= s0 || s1 > frames || s1 - s0 < 256 || rate < 8000) continue;
    const int len = (int)(s1 - s0);
    juce::AudioBuffer<float> b(1, len);
    float* x = b.getWritePointer(0);
    for (int i = 0; i < len; ++i) {
      int v = (int16_t)rd16(d + smplAt + 2 * (s0 + (size_t)i));
      if (has24 && s0 + (size_t)i < sm24Size) v = v * 256 + d[sm24At + s0 + (size_t)i];
      x[i] = has24 ? (float)v / 8388608.0f : (float)v / 32768.0f;
    }
    int end = len;
    // a pitch of 255 means none: treated as a hit (a drum), no waves to follow
    cleanTake(b, (double)rate, 0, pitch > 127 ? 60 : pitch, pitch > 127, mode, rep, end, false);
    for (int i = 0; i < len; ++i) {
      const float v = juce::jlimit(-1.0f, 1.0f, x[i]);
      if (has24) {
        const int q = juce::jlimit(-8388608, 8388607, (int)std::lround(v * 8388607.0f));
        const int hi = q >> 8, lo = q & 255;
        d[smplAt + 2 * (s0 + (size_t)i)] = (uint8_t)(hi & 255);
        d[smplAt + 2 * (s0 + (size_t)i) + 1] = (uint8_t)((hi >> 8) & 255);
        if (s0 + (size_t)i < sm24Size) d[sm24At + s0 + (size_t)i] = (uint8_t)lo;
      } else {
        const int q = juce::jlimit(-32767, 32767, (int)std::lround(v * 32767.0f));
        d[smplAt + 2 * (s0 + (size_t)i)] = (uint8_t)(q & 255);
        d[smplAt + 2 * (s0 + (size_t)i) + 1] = (uint8_t)((q >> 8) & 255);
      }
    }
  }
  out.getParentDirectory().createDirectory();
  if (!out.replaceWithData(data.getData(), data.getSize())) return in.getFileName() + ": the cleaned copy could not be saved";
  juce::String r = out.getFileName() + ": " + juce::String(rep.takes) + " samples, " +
                   (rep.hitches > 0 ? juce::String(rep.hitches) + " hitch(es) repaired" : juce::String("no hitches found"));
  if (mode == CleanMode::All)
    r << (rep.noiseCutDb > 0 ? ", background noise lowered where there was silence to learn it from"
                             : ", no silence in the samples to learn the noise from (for that, clean from the "
                               "recordings: Make SoundFont again)");
  return r;
}

juce::String cleanWav(const juce::File& in, const juce::File& out, CleanMode mode) {
  juce::WavAudioFormat wav;
  std::unique_ptr<juce::AudioFormatReader> rd(wav.createReaderFor(new juce::FileInputStream(in), true));
  if (!rd) return in.getFileName() + ": could not be read as a .wav";
  juce::AudioBuffer<float> b((int)rd->numChannels, (int)rd->lengthInSamples);
  rd->read(&b, 0, (int)rd->lengthInSamples, 0, true, true);
  const double sr = rd->sampleRate;
  const int bits = juce::jmax(16, (int)rd->bitsPerSample);
  rd.reset();
  // where the sound begins: after the quiet stretch, if the file starts with one
  int start = 0;
  {
    const auto m = mono(b);
    double peak = 0;
    for (auto v : m) peak = juce::jmax(peak, (double)std::abs(v));
    for (int i = 0; i < (int)m.size(); ++i)
      if (std::abs(m[(size_t)i]) > peak * 0.05) { start = juce::jmax(0, i - (int)(0.005 * sr)); break; }
  }
  // the note, from the file name if it holds one ("060_C3_v085.wav"), else middle C
  int note = 60;
  {
    const auto nm = in.getFileNameWithoutExtension();
    const auto lead = nm.initialSectionContainingOnly("0123456789");
    if (lead.isNotEmpty() && lead.getIntValue() >= 0 && lead.getIntValue() <= 127) note = lead.getIntValue();
  }
  CleanReport rep;
  int end = b.getNumSamples();
  cleanTake(b, sr, start, note, false, mode, rep, end, true);
  out.getParentDirectory().createDirectory();
  out.deleteFile();
  auto* os = new juce::FileOutputStream(out);
  std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os, sr, (unsigned)b.getNumChannels(), bits > 24 ? 24 : bits, {}, 0));
  if (!w) { delete os; return in.getFileName() + ": the cleaned copy could not be saved"; }
  w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
  return out.getFileName() + ": " + (rep.hitches > 0 ? juce::String(rep.hitches) + " hitch(es) repaired" : juce::String("no hitches found")) +
         (mode == CleanMode::All && rep.noiseCutDb > 0 ? ", background noise " + juce::String(rep.noiseCutDb, 1) + " dB lower" : juce::String());
}

}  // namespace

juce::String cleanFile(const juce::File& in, const juce::File& out, CleanMode mode) {
  if (mode == CleanMode::Off) mode = CleanMode::All;
  if (in.hasFileExtension("sf2")) return cleanSoundFont(in, out, mode);
  if (in.hasFileExtension("wav")) return cleanWav(in, out, mode);
  return in.getFileName() + ": not a .sf2 or .wav file";
}

juce::File cleanCopyOf(const juce::File& in) {
  return in.getSiblingFile(in.getFileNameWithoutExtension() + " (clean)" + in.getFileExtension());
}

juce::StringArray cleanFiles(const juce::Array<juce::File>& files, CleanMode mode) {
  juce::StringArray out;
  if (mode == CleanMode::Off) mode = CleanMode::All;
  for (const auto& f : files) {
    if (f.isDirectory()) {
      for (const auto& w : f.findChildFiles(juce::File::findFiles, false, "*.wav"))
        if (!w.getFileNameWithoutExtension().endsWith("(clean)")) out.add(cleanWav(w, cleanCopyOf(w), mode));
    } else if (f.hasFileExtension("sf2")) {
      out.add(cleanSoundFont(f, cleanCopyOf(f), mode));
    } else if (f.hasFileExtension("wav")) {
      out.add(cleanWav(f, cleanCopyOf(f), mode));
    } else {
      out.add(f.getFileName() + ": not a .sf2 or .wav file");
    }
  }
  return out;
}

}  // namespace ms
