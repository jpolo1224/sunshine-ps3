// Runs a whole texture pack through ps3_packs.cpp on a computer: packs_test <folder with the pack> [out.ppm]
#include <stdarg.h>
#include <atomic>
#include <chrono>
#include <map>
#include <thread>
#include "../src/ps3_packs.cpp"
extern "C" void port_log(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
int main(int argc, char** argv) {
    if (xxh("", 0) != 0xEF46DB3751D8E999ull || xxh("abc", 3) != 0x44BC2CF5AD770999ull) { puts("the hash is WRONG"); return 1; }
    const int n = packs_open(argv[1]);
    s_keep = false;
    std::atomic<int> at{0}, bad{0}, odd{0};
    std::atomic<uint64_t> bytes{0};
    std::vector<std::thread> pool;
    std::vector<HdPicture> all(n);
    std::vector<Bytes> data(n);
    const auto start = std::chrono::steady_clock::now();
    for (int t = 0; t < 6; t++) pool.emplace_back([&] {
        for (int i; (i = at++) < n;) {
            HdPicture p{};
            p.id = i;
            if (!make(s_entries[i], {}, p, data[i])) { bad++; const Entry& e = s_entries[i]; printf("left out: %ux%u format %u, %u bytes\n", e.w, e.h, e.fmt, e.size); continue; }
            uint32_t want = 0;
            for (uint32_t l = 0; l < p.levels; l++) want += blockBytes(std::max(1u, p.w >> l), std::max(1u, p.h >> l), p.dxt5);
            if (want != p.bytes || std::max(p.w, p.h) > MOST) puts("WRONG size");
            odd += p.linear;
            bytes += p.bytes;
            all[i] = p;
        }
    });
    for (auto& t : pool) t.join();
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    printf("%d made, %d left out, %d of odd sizes, %.1f MB in all, %.1f s of one core\n", n - int(bad), int(bad), int(odd), bytes / 1048576.0, s * 6);
    // kept and read back
    s_keep = true;
    int differ = 0, k = 0;
    for (int i = 0; i < n; i += 97) {
        if (data[i].empty()) continue;
        HdPicture p = all[i], q{};
        p.data = data[i].data();
        keep(s_entries[i], p);
        k++;
        if (!take(s_entries[i], q) || q.w != p.w || q.levels != p.levels || q.bytes != p.bytes || memcmp(q.data, p.data, p.bytes)) differ++;
        free(q.data);
    }
    printf("kept and read back: %d, %d differ\n", k, differ);
    if (argc > 2) {  // a sheet: 8 x 6 pictures of 128 x 128, over grey, the lower half of each a level down
        const int C = 8, R = 6, S = 128;
        Bytes sheet(size_t(C) * R * S * S * 3, 128);
        for (int c = 0; c < C * R; c++) {
            int i = int((c * 7919ll + 13) % n);
            while (data[i].empty()) i = (i + 1) % n;
            const HdPicture& p = all[i];
            const uint32_t l = p.levels > 2 && c % 2 ? 2 : 0, w = std::max(1u, p.w >> l), h = std::max(1u, p.h >> l), unit = p.dxt5 ? 16 : 8;
            size_t off = 0;
            for (uint32_t q = 0; q < l; q++) off += blockBytes(std::max(1u, p.w >> q), std::max(1u, p.h >> q), p.dxt5);
            for (int y = 0; y < S; y++)
                for (int x = 0; x < S; x++) {
                    const uint32_t sx = x * w / S, sy = y * h / S;
                    uint8_t b[64];
                    decode(&data[i][off + (size_t(sy / 4) * ((w + 3) / 4) + sx / 4) * unit], p.dxt5, b, 16);
                    const uint8_t* t = b + (sy % 4) * 16 + (sx % 4) * 4;
                    uint8_t* o = &sheet[((size_t(c / C) * S + y) * C * S + (c % C) * S + x) * 3];
                    for (int j = 0; j < 3; j++) o[j] = uint8_t((t[j] * t[3] + 128 * (255 - t[3])) / 255);
                }
        }
        FILE* f = fopen(argv[2], "wb");
        fprintf(f, "P6 %d %d 255\n", C * S, R * S);
        fwrite(sheet.data(), sheet.size(), 1, f);
        fclose(f);
    }
}
