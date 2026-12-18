/* Link regression: emit real C++ template/exception helpers also emitted by
 * the SPIR-V bundle. Localising COMDAT names without first renaming their
 * signatures made a full title link discard the bundle's local helpers. */
#include <unordered_map>
#include <string>
#include <vector>
static std::unordered_map<std::string, std::vector<unsigned>> values;
extern "C" unsigned graphics_host_comdat(const char* key)
{
    auto& v = values[key];
    v.resize(3);
    return static_cast<unsigned>(v.size());
}
