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

// Version 0: a new std::vector for every message (what decode.cpp did before).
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

// Version 2, step 1: load the whole file into one vector with a single read.
void loadFile(const char* path, std::vector<char>& data)
{
    std::ifstream in(path, std::ios::binary);
    in.seekg(0, std::ios::end);                 // jump to the end of the file...
    long long size = in.tellg();                // ...the position there = file size in bytes
    in.seekg(0, std::ios::beg);                 // back to the start
    data.resize(size);
    in.read(data.data(), size);                 // one read for everything
}

// Version 2, step 2: walk the bytes in memory with a position, no stream at all.
PassResult walkMemory(const std::vector<char>& data)
{
    PassResult r = {0, 0};
    long long pos = 0;
    long long size = data.size();
    while (pos + 2 <= size)
    {
        int length = static_cast<unsigned char>(data[pos]) * 256
                   + static_cast<unsigned char>(data[pos + 1]);
        if (length == 0) break;
        if (pos + 2 + length > size) break;     // last message is chopped

        r.messages++;
        r.checksum += static_cast<unsigned char>(data[pos + 2]);   // type byte
        pos = pos + 2 + length;                 // the rule from the first night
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

    // Version 2: load everything once, then walk memory. Timed in two parts.
    std::vector<double> loadTimes;
    std::vector<double> walkTimes;
    for (int run = 1; run <= 5; run++)
    {
        std::vector<char> data;
        std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
        loadFile(path, data);
        std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();
        PassResult w = walkMemory(data);
        std::chrono::steady_clock::time_point t2 = std::chrono::steady_clock::now();

        double loadNs = std::chrono::duration<double, std::nano>(t1 - t0).count() / w.messages;
        double walkNs = std::chrono::duration<double, std::nano>(t2 - t1).count() / w.messages;
        loadTimes.push_back(loadNs);
        walkTimes.push_back(walkNs);
        std::cout << "memory run " << run << ": load " << loadNs << " ns/msg, walk "
                  << walkNs << " ns/msg";
        if (w.messages != warm.messages || w.checksum != warm.checksum)
            std::cout << "  MISMATCH!";
        std::cout << "\n";
    }
    double ml = median(loadTimes);
    double mw = median(walkTimes);
    std::cout << "median load: " << ml << " ns/msg, median walk: " << mw
              << " ns/msg, load + walk: " << ml + mw << " ns/msg = "
              << 1000.0 / (ml + mw) << " M msgs/s\n";
    return 0;
}