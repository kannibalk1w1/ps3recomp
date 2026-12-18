#include "rsx_fp_decompiler.h"
#include "rsx_test_programs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define REQUIRE(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c); abort(); \
} } while (0)

int main(int argc, char** argv)
{
    if (argc == 2 && !strcmp(argv[1], "--negative-control")) REQUIRE(0);
    u8 fp[16];
    rsx_test_fp_instr(fp, RSX_TEST_FP_OPC(RSX_TEST_FP_OP_MOV) | RSX_TEST_FP_MASK_XYZW |
        RSX_TEST_FP_INSRC(3) | RSX_TEST_FP_END,
        RSX_TEST_FP_SRC_INPUT | RSX_TEST_FP_SWZ(1, 1, 1, 1));
    char hlsl[65536]; u32 constants = 99;
    REQUIRE(rsx_fp_decompile_buffered_ex(fp, sizeof fp, 0x40, 0, hlsl, sizeof hlsl, &constants) >= 0);
    REQUIRE(constants == 0 && strstr(hlsl, "float4 fp_constants[1]"));
    const char* alpha = strstr(hlsl, "    float4 fp_alpha;");
    const char* fog = strstr(hlsl, "    float4 fp_fog;");
    REQUIRE(alpha && fog && alpha < fog);
    REQUIRE((strstr(hlsl, "_fogc.yyyy") || strstr(hlsl, "_fogc).yyyy")) &&
            strstr(hlsl, "saturate(_fogc.y)"));
    REQUIRE(strstr(hlsl, "float _q = 4.709") && !strstr(hlsl, "pow(4.709"));
    REQUIRE(rsx_fp_apply_depth_bounds(hlsl, sizeof hlsl, 15) == 1);
    alpha = strstr(hlsl, "    float4 fp_alpha;");
    const char* bounds = strstr(hlsl, "    float4 fp_dbounds;");
    fog = strstr(hlsl, "    float4 fp_fog;");
    REQUIRE(alpha && bounds && fog && alpha < bounds && bounds < fog);
    REQUIRE(rsx_fp_decompile_ex(fp, sizeof fp, 0x40, 0, hlsl, sizeof hlsl) >= 0);
    REQUIRE(strstr(hlsl, "float4 _fogc = input.fog;") && !strstr(hlsl, "float4 fp_fog;"));
    puts("FP fog layout: PASS (buffered equation, alpha/bounds/fog offsets, non-buffered API preserved)");
    return 0;
}
