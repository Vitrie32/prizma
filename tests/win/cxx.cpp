// C++ runtime: iostream, strings, containers, algorithms. No exceptions are thrown here.
#include <algorithm>
#include <iostream>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

struct Shape {
    virtual ~Shape() {}
    virtual double area() const = 0;
    virtual const char *name() const = 0;
};
struct Square : Shape {
    double s;
    explicit Square(double s) : s(s) {}
    double area() const override { return s * s; }
    const char *name() const override { return "kare"; }
};
struct Circle : Shape {
    double r;
    explicit Circle(double r) : r(r) {}
    double area() const override { return 3.14159265358979 * r * r; }
    const char *name() const override { return "daire"; }
};

static int global_ctor_ran = 0;
struct GlobalInit { GlobalInit() { global_ctor_ran = 1; } } global_init;

int main(int argc, char **argv) {
    std::cout << "Merhaba C++ d\xc3\xbcnyas\xc4\xb1! argc=" << argc << std::endl;
    std::cout << "global constructor ran: " << global_ctor_ran << "\n";

    std::string s = "Prizma";
    s += " ile ";
    s.append("C++");
    std::cout << s << " (" << s.size() << " chars)\n";
    std::cout << "find: " << s.find("ile") << " substr: " << s.substr(0, 6) << "\n";

    std::vector<int> v = { 5, 2, 8, 1, 9, 3 };
    std::sort(v.begin(), v.end());
    std::cout << "sorted:";
    for (int x : v) std::cout << ' ' << x;
    std::cout << "\nsum=" << std::accumulate(v.begin(), v.end(), 0) << "\n";

    std::map<std::string, int> m;
    m["elma"] = 3;
    m["armut"] = 5;
    m["muz"] = 1;
    for (const auto &kv : m) std::cout << kv.first << "=" << kv.second << " ";
    std::cout << "\n";

    std::vector<Shape *> shapes = { new Square(3), new Circle(2) };
    for (Shape *sh : shapes) { std::cout << sh->name() << " alan=" << sh->area() << "\n"; delete sh; }

    std::ostringstream os;
    os << 42 << ' ' << 3.5 << ' ' << std::hex << 255;
    std::cout << "ostringstream: " << os.str() << "\n";
    std::istringstream is("17 2.25 kelime");
    int i; double d; std::string w;
    is >> i >> d >> w;
    std::cout << "istringstream: " << i << " " << d << " " << w << "\n";

    std::string line;
    if (std::getline(std::cin, line)) std::cout << "stdin: " << line << "\n";
    std::cerr << "cerr works\n";
    return 0;
}
