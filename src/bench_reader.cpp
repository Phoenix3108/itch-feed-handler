#include <iostream>
#include <fstream>
#include <vector>
#include <chrono>
#include <algorithm>

// Result of one pass over the file: how many messages, plus a checksum
// (sum of all type bytes) so the compiler can't skip the work.
struct PassResult {
    long long messages;
    long long checksum;
};

// Version 0: a new std::vector for every message (what decode.cpp does now).
PassResult readInside(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    PassResult r = {0, 0};
    while (true)
    {
        char lenBuf[2];
        in.read(lenBuf, 2);
        if (in.gcount() < 2) break;
        int length = static_cast<unsigned char>(lenBuf[0]) * 256
                   + static_cast<unsigned char>(lenBuf[1]);
        if (length == 0) break;

        std::vector<char> msg(length);          // new memory every message
        in.read(msg.data(), length);
        if (in.gcount() < length) break;

        r.messages++;
        r.checksum += static_cast<unsigned char>(msg[0]);
    }
    return r;
}

// Version 1: one buffer, created once, reused for every message.
PassResult readOutside(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    PassResult r = {0, 0};
    std::vector<char> msg(65536);               // biggest possible message (2-byte length)
    while (true)
    {
        char lenBuf[2];
        in.read(lenBuf, 2);
        if (in.gcount() < 2) break;
        int length = static_cast<unsigned char>(lenBuf[0]) * 256
                   + static_cast<unsigned char>(lenBuf[1]);
        if (length == 0) break;

        in.read(msg.data(), length);            // same memory every message
        if (in.gcount() < length) break;

        r.messages++;
        r.checksum += static_cast<unsigned char>(msg[0]);
    }
    return r;
}

// Times one pass and returns nanoseconds per message.
double timePass(const char* path, bool outside, PassResult& result)
{
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    if (outside)
        result = readOutside(path);
    else
        result = readInside(path);
    std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now();
    double ns = std::chrono::duration<double, std::nano>(end - start).count();
    return ns / result.messages;
}

double median(std::vector<double> v)
{
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cout << "usage: ./bench_reader <file>\n";
        return 1;
    }
    const char* path = argv[1];

    // Warm-up pass: the first read of a file may come from disk; after that
    // it is in the OS's memory (page cache). Not counted.
    PassResult warm;
    double first = timePass(path, false, warm);
    std::cout << "warm-up (not counted): " << first << " ns/msg, "
              << warm.messages << " messages\n";

    std::vector<double> inside;
    std::vector<double> outside;
    for (int run = 1; run <= 5; run++)              // alternate: in, out, in, out ...
    {
        PassResult a;
        PassResult b;
        double ti = timePass(path, false, a);
        double to = timePass(path, true, b);
        inside.push_back(ti);
        outside.push_back(to);
        std::cout << "run " << run << ": inside " << ti << " ns/msg, outside "
                  << to << " ns/msg";
        if (a.messages != b.messages || a.checksum != b.checksum)
            std::cout << "  MISMATCH!";
        std::cout << "\n";
    }

    double mi = median(inside);
    double mo = median(outside);
    std::cout << "median inside:  " << mi << " ns/msg = " << 1000.0 / mi << " M msgs/s\n";
    std::cout << "median outside: " << mo << " ns/msg = " << 1000.0 / mo << " M msgs/s\n";
    std::cout << "outside is " << (mi - mo) / mi * 100.0 << "% faster\n";
    return 0;
}