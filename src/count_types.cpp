#include <iostream>
#include <fstream>
#include <vector>

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cout << "usage: ./count_types <file>\n";
        return 1;
    }
    std::ifstream in(argv[1], std::ios::binary);   // argv[1] = file path from the command line
    if (!in) {
        std::cout << "cannot open file\n";
        return 1;
    }

    std::vector<long long> counts(256, 0);

    while (true)
    {
        // 1. read the 2-byte length
        char lenBuf[2];
        in.read(lenBuf, 2);
        if (in.gcount() < 2) {
            break;   // end of file
        }
        unsigned char b0 = static_cast<unsigned char>(lenBuf[0]);
        unsigned char b1 = static_cast<unsigned char>(lenBuf[1]);
        int length = b0 * 256 + b1;   // big-endian
        if (length == 0) {
            break;   // never happens in real ITCH; protects msg[0] below
        }

        // 2. read the message itself
        std::vector<char> msg(length);
        in.read(msg.data(), length);
        if (in.gcount() < length) {
            break;   // last message is chopped (file was cut mid-message)
        }

        // 3. count it by type (first byte of the message)
        unsigned char type = static_cast<unsigned char>(msg[0]);
        counts[type]++;
    }

    long long totmsgs = 0;
    for (int i = 0; i <= 255; i++)
    {
        if (counts[i] > 0)
        {
            totmsgs += counts[i];
            std::cout << static_cast<char>(i) << ": " << counts[i] << "\n";
        }
    }
    std::cout << "Total messages: " << totmsgs << "\n";
    return 0;
}