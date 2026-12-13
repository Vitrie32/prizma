// C++ exceptions: throw and catch across frames, destructors during unwinding, rethrow, std exceptions.
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

struct Tracer {
    const char *name;
    explicit Tracer(const char *n) : name(n) { std::cout << "  ctor " << name << "\n"; }
    ~Tracer() { std::cout << "  dtor " << name << "\n"; }
};

struct MyError {
    int code;
    std::string what;
};

static void level3(int mode) {
    Tracer t("level3");
    if (mode == 1) throw 42;
    if (mode == 2) throw std::runtime_error("calisma zamani hatasi");
    if (mode == 3) throw MyError{7, "ozel hata"};
    if (mode == 4) throw std::string("dizgi");
    std::cout << "  level3 returns normally\n";
}

static void level2(int mode) {
    Tracer t("level2");
    level3(mode);
    std::cout << "  level2 after level3\n";
}

static int level1(int mode) {
    Tracer t("level1");
    try {
        level2(mode);
        return 0;
    } catch (int v) {
        std::cout << "  caught int " << v << "\n";
        return 1;
    } catch (const std::runtime_error &e) {
        std::cout << "  caught runtime_error: " << e.what() << "\n";
        return 2;
    } catch (const MyError &e) {
        std::cout << "  caught MyError " << e.code << " " << e.what << "\n";
        return 3;
    }
}

int main() {
    for (int mode = 0; mode <= 3; mode++) {
        std::cout << "mode " << mode << "\n";
        int result = level1(mode);
        std::cout << "  result " << result << "\n";
    }
    std::cout << "rethrow\n";
    try {
        try {
            level3(4);
        } catch (const std::string &s) {
            std::cout << "  inner caught " << s << ", rethrowing\n";
            throw;
        }
    } catch (...) {
        std::cout << "  outer caught something\n";
    }
    try {
        std::vector<int> v(3);
        (void)v.at(10);
    } catch (const std::out_of_range &e) {
        std::cout << "out_of_range caught\n";
    }
    try {
        throw std::logic_error("mantik");
    } catch (const std::exception &e) {
        std::cout << "exception: " << e.what() << "\n";
    }
    std::cout << "done\n";
    return 0;
}
