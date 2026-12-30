// book.cpp - rebuild Nasdaq's book.
//   layer 1: order map    (order ID -> one order)
//   layer 2: price levels (for each stock: price -> total shares, bids and asks)
#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <map>
#include <unordered_map>
#include <sys/mman.h>   // mmap, munmap
#include <sys/stat.h>   // fstat, struct stat
#include <fcntl.h>      // open, O_RDONLY
#include <unistd.h>     // close
#include "itch.h"

// One live (resting) order, as remembered from its Add.
struct Order {
    int locate;          // which stock
    char side;           // 'B' or 'S'
    long long price;     // 4 implied decimals
    long long shares;    // shares still resting
};

// A short name for the map type: order ID -> Order.
using OrderMap = std::unordered_map<unsigned long long, Order>;

// One side of one stock's book: price -> total shares resting at that price.
// std::map keeps prices sorted: begin() = lowest price, rbegin() = highest price.
using Levels = std::map<long long, long long>;

// One stock's book: its bid levels and its ask levels.
struct StockBook {
    Levels bids;         // best bid = highest price = bids.rbegin()
    Levels asks;         // best ask = lowest price  = asks.begin()
};

// Counters for things that should never happen in a correct feed + handler.
struct Errors {
    long long unknownId = 0;     // E/C/X/D/U for an ID we don't have
    long long tooMany = 0;       // executed/cancelled more shares than the order has
    long long duplicateId = 0;   // Add for an ID that is already live
    long long levelMissing = 0;  // tried to take shares from a level that doesn't have them
};

// Measurement switch: false in "map" mode, so only the order map (layer 1) is updated.
bool useLevels = true;

// Picks the right side of a stock's book for an order's side.
Levels& sideOf(StockBook& book, char side)
{
    if (side == 'B')
        return book.bids;
    return book.asks;
}

// Layer 2: put `shares` onto the level at `price`.
void addToLevel(StockBook& book, char side, long long price, long long shares)
{
    if (!useLevels) return;
    Levels& levels = sideOf(book, side);
    levels[price] += shares;     // a new price starts at 0, then gets the shares
}

// Layer 2: take `shares` off the level at `price`; remove the level if it reaches 0.
void removeFromLevel(StockBook& book, char side, long long price, long long shares, Errors& err)
{
    if (!useLevels) return;
    Levels& level = sideOf(book, side);
    Levels::iterator it = level.find(price);
    if(it == level.end() || it->second < shares)
    {
        err.levelMissing++;
        return;
    }
    it->second -= shares;
    if(it->second == 0)level.erase(it);
    return;
}

// A / F / U-new: put a new order into the map and onto its level.
void applyAdd(OrderMap& orders, std::vector<StockBook>& books,
              unsigned long long id, int locate, char side,
              long long price, long long shares, Errors& err)
{
    if (orders.find(id) != orders.end())
    {
        err.duplicateId++;
        return;
    }
    Order o;
    o.locate = locate;
    o.side = side;
    o.price = price;
    o.shares = shares;
    orders[id] = o;
    addToLevel(books[locate], side, price, shares);
}

// D: remove the order completely (all its remaining shares leave its level).
void applyDelete(OrderMap& orders, std::vector<StockBook>& books,
                 unsigned long long id, Errors& err)
{
    OrderMap::iterator it = orders.find(id);
    if (it == orders.end())
    {
        err.unknownId++;
        return;
    }
    removeFromLevel(books[it->second.locate], it->second.side, it->second.price, it->second.shares, err);
    orders.erase(it);
}

// E / C / X: take `shares` away from the order and its level; erase the order at 0.
void applyReduce(OrderMap& orders, std::vector<StockBook>& books,
                 unsigned long long id, long long shares, Errors& err)
{
    OrderMap::iterator it = orders.find(id);
    if (it == orders.end())
    {
        err.unknownId++;
        return;
    }
    if (shares > it->second.shares)
    {
        err.tooMany++;
        removeFromLevel(books[it->second.locate], it->second.side, it->second.price, it->second.shares, err);
        orders.erase(it);
        return;
    }
    removeFromLevel(books[it->second.locate], it->second.side, it->second.price, shares, err);
    it->second.shares -= shares;
    if (it->second.shares == 0)
    {
        orders.erase(it);
    }
}

// U: old order goes away; new order keeps the old locate + side, with new ID, shares, price.
void applyReplace(OrderMap& orders, std::vector<StockBook>& books,
                  unsigned long long oldId, unsigned long long newId,
                  long long shares, long long price, Errors& err)
{
    OrderMap::iterator it = orders.find(oldId);
    if (it == orders.end())
    {
        err.unknownId++;
        return;
    }
    int locate = it->second.locate;
    char side = it->second.side;
    removeFromLevel(books[locate], it->second.side, it->second.price, it->second.shares, err);
    orders.erase(it);
    applyAdd(orders, books, newId, locate, side, price, shares, err);
}

// Nanoseconds since midnight -> "HH:MM:SS" (New York time).
std::string timeStr(unsigned long long ns)
{
    unsigned long long s = ns / 1000000000ULL;
    int h = (int)(s / 3600), m = (int)(s / 60 % 60), sec = (int)(s % 60);
    std::string out = "";
    if (h < 10) out += "0";
    out += std::to_string(h) + ":";
    if (m < 10) out += "0";
    out += std::to_string(m) + ":";
    if (sec < 10) out += "0";
    out += std::to_string(sec);
    return out;
}

// Check 2 as a function: best bid >= best ask means the book is crossed (or locked).
bool isCrossed(const StockBook& b)
{
    if(!b.bids.empty() && !b.asks.empty() && b.bids.rbegin()->first >= b.asks.begin()->first) 
        return true;
    return false;
}

// One line: best bid x shares | best ask x shares | spread | how many levels each side.
void printTop(const StockBook& b, const std::string& name, const std::string& when)
{
    std::cout << "  " << when << "  " << name << "  bid ";
    if (b.bids.empty()) std::cout << "none";
    else std::cout << b.bids.rbegin()->first / 10000.0 << " x " << b.bids.rbegin()->second;
    std::cout << "  |  ask ";
    if (b.asks.empty()) std::cout << "none";
    else std::cout << b.asks.begin()->first / 10000.0 << " x " << b.asks.begin()->second;
    if (!b.bids.empty() && !b.asks.empty())
        std::cout << "  |  spread " << (b.asks.begin()->first - b.bids.rbegin()->first) / 10000.0;
    std::cout << "  |  levels " << b.bids.size() << " bid / " << b.asks.size() << " ask\n";
}

int countLevels(const std::vector<StockBook>& books)
{
    int totalLevels = 0;
    for(int i = 0; i < 65536; ++i)
    {
        totalLevels += books[i].bids.size() + books[i].asks.size();
    }
    return totalLevels;
}

enum Mode
{
    READ, DECODE, MAP, BOOK, ALL     // in order: each mode does everything the one before does, plus one more stage
};
int main(int argc, char* argv[])
{
    std::ios::sync_with_stdio(false);              // step 1: let cin use its own big buffer

    if (argc < 2) {
        std::cout << "usage: ./book <file or -> [stock] [read|decode|map|book|all]\n";
        return 1;
    }
    Mode mode;
    if (argc < 4)
        mode = ALL;
    else if ((std::string)argv[3] == "read")
    {
        mode = READ;
    }
    else if ((std::string)argv[3] == "decode")
    {
        mode = DECODE;
    }
    else if ((std::string)argv[3] == "map")
    {
        mode = MAP;
        useLevels = false;
    }
    else if ((std::string)argv[3] == "book")
    {
        mode = BOOK;
    }
    else if ((std::string)argv[3] == "all")
    {
        mode = ALL;
    }
    else
    {
        std::cout << "Invalid mode\n";
        return 1;
    }

    bool useStdin = (std::string(argv[1]) == "-"); // step 2: compare the LETTERS, not addresses
    
    const char* data = nullptr;
    long long pos = 0, size = 0;
    int fd = -1;
    void* p = nullptr;

    std::ifstream file;                            // step 3: empty box, not connected yet
    if (!useStdin) {                               // step 4: only open it for a real file
        // file.open(argv[1], std::ios::binary);
        // if (!file) {
        //     std::cout << "cannot open file\n";
        //     return 1;
        // }
        fd = open(argv[1], O_RDONLY);
        if (fd == -1)
        {
            std::cout << "cannot open file\n";
            return 1;
        }
        struct stat st;
        int temp = fstat(fd, &st);              // returns 0 on success, -1 on failure
        if (temp == -1)
        {
            std::cout << "Failed to copy into the struct\n";
            return 1;
        }
        size = st.st_size; // size in bytes: 8,251,407,909 for full.bin
        p = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0); //mmap make the file appear in memory
        if (p == MAP_FAILED)
        { 
            std::cout << "Mapping failed\n";
            return 1; 
        }
        else
        {
            data = static_cast<const char*>(p);
        }
    }

    std::istream& in = useStdin ? std::cin : file;// step 5: the label, stuck on the chosen box

    std::string target = "ARGX";
    if (argc >= 3) target = argv[2];

    OrderMap orders;
    std::vector<StockBook> books(65536);
    Errors err;
    std::vector<std::string> stockName(65536, "");
    long long messages = 0;
    std::vector<char> msg(65536);
    std::vector<char> authenticity(65536, ' ');
    std::vector<char> tradingState(65536, ' ');
    std::vector<std::string> stateReason(65536, "");
    std::vector<char> clearing(65536, 0);

    // Checks while running.
    int targetLocate = -1;                 // learned from the R message for the target stock
    long long crossedEvents = 0;           // order message left a TRADING book crossed -> bug
    long long crossedAtResume = 0;         // stock turned T while its book was crossed
    long long clearingEvents = 0;
    long long stateChanges = 0;            // H messages that changed a stock's state
    long long checksum = 0;
    std::vector<unsigned long long> snapTimes;   // when to print the target's book
    for (int h = 8; h <= 40; h++)
        snapTimes.push_back((unsigned long long)h * 1800 * 1000000000ULL);
    int nextSnap = 0;
    int execs = 0;
    std::cout << "Snapshots of " << target << ":\n";

    while (true)
    {
        const char* m = nullptr;
        if (!useStdin)
        {
            if (size - pos < 2) break;
            int length = static_cast<unsigned char>(data[pos]) * 256
                   + static_cast<unsigned char>(data[pos+1]);
            if (length == 0) break;
            if (size - pos < length + 2) break;
            m = data + pos + 2;
            pos += 2 + length;
        }
        else
        {
            char lenBuf[2];
            in.read(lenBuf, 2);
            if (in.gcount() < 2) break;
            int length = static_cast<unsigned char>(lenBuf[0]) * 256
                    + static_cast<unsigned char>(lenBuf[1]);
            if (length == 0) break;
            in.read(msg.data(), length);
            if (in.gcount() < length) break;
            m = msg.data();
        }

        int locate = readBE(m, 1, 2);
        char t = m[0];
        unsigned long long ts = readBE(m, 5, 6);
        if (mode == ALL)
        {
            while(nextSnap < (int)snapTimes.size() && ts >= snapTimes[nextSnap])
            {
                if(targetLocate >= 0)
                    printTop(books[targetLocate], target, timeStr(snapTimes[nextSnap]));
                std::cout << "Time: " << timeStr(snapTimes[nextSnap]) << " messages: " << messages << " no.of Orders: "
                        << orders.size() << " TotalLevels:" << countLevels(books) << " Executions since the last line: " 
                        << execs <<"\n";
                execs = 0;
                ++nextSnap;
            }
        }
        messages++;
        if (mode == READ)
        {
            checksum += locate;
            continue;
        }

        if (t == 'A')
        {
            AddOrder a = decodeAdd(m);
            checksum += a.orderRef;
            if (mode >= MAP) 
                applyAdd(orders, books, a.orderRef, locate, a.side, a.price, a.shares, err);
        }
        else if (t == 'F')
        {
            AddOrderMPID f = decodeAddMPID(m);
            checksum += f.a.orderRef;
            if (mode >= MAP) 
                applyAdd(orders, books, f.a.orderRef, locate, f.a.side, f.a.price, f.a.shares, err);
        }
        else if (t == 'E')
        {
            execs++;
            ExecuteOrder e = decodeExecute(m);
            checksum += e.orderRef;
            if (mode >= MAP) 
                applyReduce(orders, books, e.orderRef, e.executedShares, err);
        }
        else if (t == 'C')
        {
            execs++;
            ExecuteWithPrice c = decodeExecuteWithPrice(m);
            checksum += c.e.orderRef;
            if (mode >= MAP) 
                applyReduce(orders, books, c.e.orderRef, c.e.executedShares, err);
        }
        else if (t == 'X')
        {
            CancelOrder c = decodeCancel(m);
            checksum += c.orderRef;
            if (mode >= MAP) 
                applyReduce(orders, books, c.orderRef, c.cancelledShares, err);
        }
        else if (t == 'D')
        {
            DeleteOrder d = decodeDelete(m);
            checksum += d.orderRef;
            if (mode >= MAP) 
                applyDelete(orders, books, d.orderRef, err);
        }
        else if (t == 'U')
        {
            ReplaceOrder r = decodeReplace(m);
            checksum += r.newOrderRef;
            if (mode >= MAP) 
                applyReplace(orders, books, r.oldOrderRef, r.newOrderRef, r.shares, r.price, err);
        }
        else if (t == 'R')
        {
            StockDir s = decodeStockDir(m);
            stockName[s.locate] = s.stock;
            authenticity[s.locate] = s.authenticity;
            if (s.stock == target)
                targetLocate = s.locate;
        }
        else if (t == 'H')
        {
            char oldState = tradingState[locate];
            char newState = m[19];
            std::string reason = std::string(m + 21, 4);
            if((oldState != ' ') && (oldState != newState))
            {
                stateChanges++;
                std::cout << "  STATE " << timeStr(ts) << "  " << stockName[locate] << "  " << oldState << " -> "
                          << newState << "  reason '" << reason << "'\n";
            }
            tradingState[locate] = newState;
            stateReason[locate] = reason;
            if(newState == 'T' && isCrossed(books[locate]))
            {
                crossedAtResume++;
                std::cout << "  CROSSED AT RESUME " << timeStr(ts) << "  " << stockName[locate] << "\n";
                clearing[locate] = 1;
            }
        }
        else if (t == 'S')
        {
            std::cout << timeStr(ts) << " event letter " << m[11] << "\n";
        }

        if (mode != ALL)
        {
            continue;
        }
        if(t == 'A' || t == 'F' || t == 'E' || t == 'C' || t == 'X' || t == 'D' || t == 'U')
        {
            if(tradingState[locate] == 'T')
            {
                if(isCrossed(books[locate]))
                {   
                    if(clearing[locate]) 
                        clearingEvents++;
                    else
                    {
                        crossedEvents++;
                        if(crossedEvents <= 10)
                        {
                            std::cout << "  CROSSED WHILE TRADING " << timeStr(ts) << "  " << stockName[locate]
                                    << "  after '" << t << "'  bid " << books[locate].bids.rbegin()->first / 10000.0
                                    << "  ask " << books[locate].asks.begin()->first / 10000.0 << "\n";
                        }
                    } 
                }
                else
                    clearing[locate] = 0;
            }
        }

    }

   
    std::cout << "Messages: " << messages << "\n";
    std::cout << "Live orders at the end: " << orders.size() << "\n";
    std::cout << "Errors: unknown id " << err.unknownId
            << ", too many shares " << err.tooMany
            << ", duplicate id " << err.duplicateId
            << ", level missing " << err.levelMissing << "\n";
    std::cout << "Checksum: " << checksum << "\n";

    // Check 1: every share in the order map is on exactly one level, and nothing else is.
    long long orderShares = 0;
    for (OrderMap::iterator it = orders.begin(); it != orders.end(); ++it)
        orderShares += it->second.shares;
    long long levelShares = 0;
    long long levelCount = 0;
    int stocksWithOrders = 0;
    int crossedStocks = 0;
    int crossedTrading = 0;    // crossed while trading normally: should never happen -> a bug
    int crossedNotTrading = 0; // crossed while halted/paused/quote-only: can be real
    for (int loc = 0; loc < 65536; loc++)
    {
        StockBook& b = books[loc];
        for (Levels::iterator it = b.bids.begin(); it != b.bids.end(); ++it)
            levelShares += it->second;
        for (Levels::iterator it = b.asks.begin(); it != b.asks.end(); ++it)
            levelShares += it->second;
        levelCount += b.bids.size() + b.asks.size();
        if (!b.bids.empty() || !b.asks.empty())
            stocksWithOrders++;
        // Check 2: a stock's book is crossed if best bid >= best ask.
        if (isCrossed(b))
        {
            crossedStocks++;
            if (tradingState[loc] == 'T')
                crossedTrading++;
            else
                crossedNotTrading++;
            std::cout << "CROSSED: " << stockName[loc] << " (locate " << loc
                    << ", authenticity " << authenticity[loc] << ")  best bid "
                    << b.bids.rbegin()->first / 10000.0 << "  best ask "
                    << b.asks.begin()->first / 10000.0 << "  state " << tradingState[loc]
                    << " reason '" << stateReason[loc] << "'\n";
        }
    }
    std::cout << "Shares in order map: " << orderShares << ", shares on levels: " << levelShares
            << (orderShares == levelShares ? "  (match)" : "  MISMATCH!") << "\n";
    std::cout << "Stocks with orders: " << stocksWithOrders << ", price levels: " << levelCount
            << ", crossed books: " << crossedStocks << "\n";
    std::cout << "Crossed while trading: " << crossedTrading << " (should be 0)"
            << ", crossed while not trading: " << crossedNotTrading << "\n";
    std::cout << "While running: crossed while trading " << crossedEvents << " (should be 0)"
            << ", crossed at resume " << crossedAtResume
            << ", state changes " << stateChanges << "\n";
    std::cout << "ClearingEvents: " << clearingEvents << "\n";

    // Show the top 5 levels on each side for the target stock.
    if (targetLocate >= 0)
    {
        StockBook& b = books[targetLocate];
        std::cout << "\n" << target << " at the end (" << b.bids.size() << " bid levels, "
                << b.asks.size() << " ask levels)\n";
        std::vector<Levels::iterator> topAsks;
        int n = 0;
        for (Levels::iterator it = b.asks.begin(); it != b.asks.end() && n < 5; ++it, ++n)
            topAsks.push_back(it);
        for (int i = (int)topAsks.size() - 1; i >= 0; i--)
            std::cout << "  ASK " << topAsks[i]->first / 10000.0 << " : " << topAsks[i]->second << "\n";
        std::cout << "  ----------------\n";
        n = 0;
        for (Levels::reverse_iterator it = b.bids.rbegin(); it != b.bids.rend() && n < 5; ++it, ++n)
            std::cout << "  BID " << it->first / 10000.0 << " : " << it->second << "\n";
        if (!b.bids.empty() && !b.asks.empty())
            std::cout << "  spread: " << (b.asks.begin()->first - b.bids.rbegin()->first) / 10000.0 << "\n";
    }
    if (!useStdin)
    {
        munmap(p, size);
        close(fd);
    }
    return 0;
}