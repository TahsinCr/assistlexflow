#pragma once

#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace alf_test {

struct TestCase {
    const char * name;
    void (*fn)();
};

std::vector<TestCase> & registry();

struct Registrar {
    Registrar(const char * name, void (*fn)());
};

inline void fail(const std::string & msg, const char * file, int line) {
    std::ostringstream oss;
    oss << file << ":" << line << ": " << msg;
    throw std::runtime_error(oss.str());
}

}  // namespace alf_test

#define ALF_TEST(name)                                                       \
    static void test_fn_##name();                                            \
    static ::alf_test::Registrar reg_##name(#name, &test_fn_##name);         \
    static void test_fn_##name()

#define ALF_CHECK(cond)                                                      \
    do {                                                                     \
        if (!(cond)) {                                                       \
            ::alf_test::fail("check failed: " #cond, __FILE__, __LINE__);    \
        }                                                                    \
    } while (false)

#define ALF_CHECK_EQ(a, b)                                                   \
    do {                                                                     \
        const auto & _a = (a);                                               \
        const auto & _b = (b);                                               \
        if (!(_a == _b)) {                                                   \
            std::ostringstream _oss;                                         \
            _oss << "expected equality: " #a " != " #b;                      \
            ::alf_test::fail(_oss.str(), __FILE__, __LINE__);                \
        }                                                                    \
    } while (false)
