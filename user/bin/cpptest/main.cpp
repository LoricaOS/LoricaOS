#include <iostream>
#include <vector>
#include <string>
#include <stdexcept>
#include <memory>

struct Shape { virtual ~Shape() = default; virtual std::string name() const = 0; };
struct Circle : Shape { std::string name() const override { return "circle"; } };

static int risky(int x) { if (x < 0) throw std::runtime_error("negative"); return x * 2; }

int main() {
    std::vector<std::string> v;
    for (int i = 0; i < 5; i++) v.push_back("item" + std::to_string(i));
    std::string joined;
    for (const auto& s : v) {
        if (!joined.empty()) joined += " ";
        joined += s;
    }
    std::cout << "vec: " << joined << "\n";

    std::unique_ptr<Shape> sh = std::make_unique<Circle>();
    const auto name = sh->name();
    std::cout << "poly: " << name << "\n";

    std::string caught;
    try {
        risky(-1);
    } catch (const std::exception& e) {
        caught = e.what();
        std::cout << "caught: " << caught << "\n";
    }
    const int doubled = risky(21);
    std::cout << "doubled: " << doubled << std::endl;

    if (joined != "item0 item1 item2 item3 item4" || name != "circle" ||
        !dynamic_cast<Circle*>(sh.get()) || caught != "negative" ||
        doubled != 42 || !std::cout) {
        std::cerr << "CPPTEST_FAIL\n";
        return 1;
    }
    std::cout << "CPPTEST_OK" << std::endl;
    return std::cout ? 0 : 1;
}
