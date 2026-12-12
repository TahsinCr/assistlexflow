#include "test_harness.hpp"

#include <iostream>
#include <vector>

namespace alf_test {

std::vector<TestCase> & registry() {
    static std::vector<TestCase> tests;
    return tests;
}

Registrar::Registrar(const char * name, void (*fn)()) {
    registry().push_back({name, fn});
}

}  // namespace alf_test

int main() {
    int passed = 0;
    int failed = 0;
    for (const auto & tc : alf_test::registry()) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << '\n';
            ++passed;
        } catch (const std::exception & ex) {
            std::cerr << "[FAIL] " << tc.name << ": " << ex.what() << '\n';
            ++failed;
        } catch (...) {
            std::cerr << "[FAIL] " << tc.name << ": unknown exception\n";
            ++failed;
        }
    }
    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}
