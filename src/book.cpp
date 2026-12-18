// book.cpp - rebuild Nasdaq's live orders (layer 1: the order map).
#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <unordered_map>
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

// Counters for things that should never happen in a correct feed + handler.
struct Errors {
    long long unknownId = 0;     // E/C/X/D/U for an ID we don't have
    long long tooMany = 0;       // executed/cancelled more shares than the order has
    long long duplicateId = 0;   // Add for an ID that is already live
};

// A / F / U-new: put a new order into the map.
void applyAdd(OrderMap& orders,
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
}

// D: remove the order completely.
void applyDelete(OrderMap& orders,
                 unsigned long long id, Errors& err)
{
    OrderMap::iterator it = orders.find(id);
    if (it == orders.end())
    {
        err.unknownId++;
        return;
    }
    orders.erase(it);
}

// E / C / X: take `shares` away from the order; erase it if nothing is left.
void applyReduce(OrderMap& orders, unsigned long long id, long long shares, Errors& err)
{
    OrderMap::iterator it = orders.find(id);
    if(it == orders.end())
    {
        err.unknownId++;
        return;
    }
    if(shares > it->second.shares)
    {
        err.tooMany++;
        orders.erase(it);
        return;
    }
    it->second.shares -= shares;
    if(it->second.shares == 0)orders.erase(it);
    return;
}

// U: old order goes away; new order keeps the old locate + side, with new ID, shares, price.
void applyReplace(OrderMap& orders, unsigned long long oldId, unsigned long long newId,
                  long long shares, long long price, Errors& err)
{
    OrderMap::iterator it = orders.find(oldId);
    if(it == orders.end())
    {
        err.unknownId++;
        return;
    }
    int locate = it->second.locate;
    char side = it->second.side;
    orders.erase(it);
    applyAdd(orders, newId, locate, side, price, shares, err);
}

int main(int argc, char* argv[])
{
    if (argc < 2) {
        std::cout << "usage: ./book <file>\n";
        return 1;
    }
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::cout << "cannot open file\n";
        return 1;
    }

    OrderMap orders;
    Errors err;
    std::vector<std::string> stockName(65536, "");
    long long messages = 0;
    long long peakLive = 0;
    std::vector<char> msg(65536);

    while (true)
    {
        char lenBuf[2];
        in.read(lenBuf, 2);
        if (in.gcount() < 2) break;
        int length = static_cast<unsigned char>(lenBuf[0]) * 256
                   + static_cast<unsigned char>(lenBuf[1]);
        if (length == 0) break;
        in.read(msg.data(), length);
        if (in.gcount() < length) break;
        messages++;

        int locate = readBE(msg, 1, 2);
        char t = msg[0];
        if (t == 'A')
        {
            AddOrder a = decodeAdd(msg);
            applyAdd(orders, a.orderRef, locate, a.side, a.price, a.shares, err);
        }
        else if (t == 'F')
        {
            AddOrderMPID f = decodeAddMPID(msg);
            applyAdd(orders, f.a.orderRef, locate, f.a.side, f.a.price, f.a.shares, err);
        }
        else if (t == 'E')
        {
            ExecuteOrder e = decodeExecute(msg);
            applyReduce(orders, e.orderRef, e.executedShares, err);
        }
        else if (t == 'C')
        {
            ExecuteWithPrice c = decodeExecuteWithPrice(msg);
            applyReduce(orders, c.e.orderRef, c.e.executedShares, err);
        }
        else if (t == 'X')
        {
            CancelOrder c = decodeCancel(msg);
            applyReduce(orders, c.orderRef, c.cancelledShares, err);
        }
        else if (t == 'D')
        {
            DeleteOrder d = decodeDelete(msg);
            applyDelete(orders, d.orderRef, err);
        }
        else if (t == 'U')
        {
            ReplaceOrder r = decodeReplace(msg);
            applyReplace(orders, r.oldOrderRef, r.newOrderRef, r.shares, r.price, err);
        }
        else if (t == 'R')
        {
            StockDir s = decodeStockDir(msg);
            stockName[s.locate] = s.stock;
        }

        if ((long long)orders.size() > peakLive) peakLive = orders.size();
    }

    std::cout << "Messages: " << messages << "\n";
    std::cout << "Live orders at the end: " << orders.size() << "\n";
    std::cout << "Most live orders at once: " << peakLive << "\n";
    std::cout << "Errors: unknown id " << err.unknownId
              << ", too many shares " << err.tooMany
              << ", duplicate id " << err.duplicateId << "\n";

    if (orders.size() <= 10)
    {
        for (OrderMap::iterator it = orders.begin();
             it != orders.end(); ++it)
        {
            std::cout << "  #" << it->first << " " << stockName[it->second.locate] << " "
                      << it->second.side << " " << it->second.shares << " @ "
                      << it->second.price / 10000.0 << "\n";
        }
    }
    return 0;
}