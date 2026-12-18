/* Retail-shaped NV3089 split/atlas coherence, using synthetic pixels only. */
#include "../bridge/rsx_vk_bridge.h"
#include "rsx_scaled_blit.h"
#include "rsx_test_programs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); abort(); } } while (0)
#define LOCAL (16u << 20)
#define MAIN (288u << 20)
#define SIZE (320u << 20)
#define ATLAS 0x0E300000u
#define M(m,v) rsx_vkb_method(0,m,v)
uint8_t* vm_base;
uint32_t ppu_vm_size;
static const uint8_t* reader(void* u, uint32_t loc, uint32_t off, uint32_t n)
{ (void)u; uint64_t ea=(loc?MAIN:LOCAL)+(uint64_t)off; return loc<=1 && ea+n<=SIZE?vm_base+ea:NULL; }
static uint32_t bits(float f) { uint32_t b; memcpy(&b,&f,4); return b; }
static void put(uint32_t ea,uint32_t b)
{ for(unsigned k=0;k<4;k++) vm_base[ea+k]=b>>(24-8*k); }
static void surface(uint32_t off,uint32_t w,uint32_t h,uint32_t pitch)
{
    M(0x0194,0xFEED0000u); M(0x0210,off); M(0x020C,pitch); M(0x0208,0x148);
    M(0x0200,w<<16); M(0x0204,h<<16); M(0x0220,1);
    M(0x0A00,w<<16); M(0x0A04,h<<16); M(0x08C0,w<<16); M(0x08C4,h<<16);
    M(0x0A20,bits(w*0.5f)); M(0x0A30,bits(w*0.5f));
    M(0x0A24,bits(h*0.5f)); M(0x0A34,bits(-(float)h*0.5f));
    M(0x0A28,bits(0.5f)); M(0x0A38,bits(0.5f)); M(0x0A2C,0); M(0x0A3C,0);
}
static void clear(uint32_t c) { M(0x1D90,c); M(0x1D94,0xF0); }
static void copy_strip(uint32_t x,uint32_t w)
{
    uint32_t src=x*4,dst=ATLAS+x*4;
    rsx_vkb_guest_read(0,src,5120,w*4,720);
    rsx_vkb_guest_read(0,dst,10240,w*4,720);
    struct rsx_scaled_blit_desc d={0};
    d.src=vm_base+LOCAL+src; d.dst=vm_base+LOCAL+dst;
    d.src_pitch=5120; d.dst_pitch=10240;
    d.in_width=d.out_width=d.clip_width=w;
    d.in_height=d.out_height=d.clip_height=720;
    d.ds_dx=d.dt_dy=0x100000; d.src_format=3; d.dst_format=10;
    REQUIRE(rsx_scaled_blit(&d)==RSX_SCALED_BLIT_OK);
    rsx_vkb_guest_wrote(0,dst,10240,w*4,720);
}
static void pixel(uint32_t off,uint32_t x,uint32_t y,uint32_t pitch,uint32_t c)
{
    const uint8_t* p=vm_base+LOCAL+off+y*pitch+x*4;
    uint32_t got=(uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];
    REQUIRE(got==c);
}
static void sample(uint32_t offset,uint32_t w,uint32_t h,uint32_t expected)
{
    surface(0x800000,64,64,256); clear(0xFF000000);
    uint8_t vp[32]; rsx_test_vp_mov_out(vp,0,RSX_TEST_VP_SWZ_IDENT,0,0);
    rsx_test_vp_mov_out(vp+16,3,RSX_TEST_VP_SWZ_IDENT,7,1);
    M(0x1E9C,0);
    for(unsigned k=0;k<8;k++) { uint32_t b; memcpy(&b,vp+k*4,4); M(0x0B80+k*4,b); }
    M(0x1EA0,0); M(0x08E4,0x20002); M(0x1D60,0x40);
    M(0x1680,0x80010000); M(0x1740,2|(4<<4)|(32<<8));
    M(0x168C,0x80010010); M(0x174C,2|(4<<4)|(32<<8));
    const float p[3][4]={{-1,-1,0,1},{3,-1,0,1},{-1,3,0,1}};
    for(unsigned i=0;i<3;i++) for(unsigned k=0;k<8;k++)
        put(MAIN+0x10000+i*32+k*4,bits(k<4?p[i][k]:k==7?1.0f:0.5f));
    M(0x1A00,offset); M(0x1A04,1|(2<<4)|(0xA5<<8)|(1<<16));
    M(0x1A0C,0x80000000); M(0x1A10,0xAAE4); M(0x1A18,(w<<16)|h); M(0x1840,10240);
    M(0x1808,5); M(0x1814,2u<<24); M(0x1808,0);
    REQUIRE(rsx_vkb_present_buffer(2)==0);
    uint32_t got=rsx_vkb_readback_center();
    fprintf(stderr,"sample offset=%08X %ux%u actual=%08X expected=%08X\n",offset,w,h,got,expected);
    REQUIRE(got==expected && rsx_vkb_guest_draws()==1);
}
int main(void)
{
    REQUIRE(setenv("PS3RECOMP_VKB_POLICY","development-gpu-depth",1)==0);
    vm_base=calloc(1,SIZE); REQUIRE(vm_base); ppu_vm_size=SIZE;
    memset(vm_base+LOCAL+ATLAS,0xA5,10240*720);
    rsx_test_fp_tex_r0_tc0(vm_base+MAIN+0x20000,0);
    rsx_vkb_set_guest_reader(reader,NULL); REQUIRE(rsx_vkb_init(1280,720,"postprocess-transfer")==0);
    rsx_vkb_display_buffer(0,0,5120,1280,720);
    rsx_vkb_display_buffer(1,ATLAS,10240,640,360);
    rsx_vkb_display_buffer(2,0x800000,256,64,64);
    surface(0,1280,720,5120); clear(0xFF204080);
    M(0x08C0,(256u<<16)|1024); clear(0xFFB06010);
    surface(ATLAS,640,360,10240); clear(0xFF000000);
    copy_strip(0,1024); copy_strip(1024,256);
    for(unsigned y=0;y<720;y++) {
        pixel(ATLAS,0,y,10240,0xFF204080); pixel(ATLAS,1023,y,10240,0xFF204080);
        pixel(ATLAS,1024,y,10240,0xFFB06010); pixel(ATLAS,1279,y,10240,0xFFB06010);
        pixel(ATLAS,1280,y,10240,0xA5A5A5A5); pixel(ATLAS,2559,y,10240,0xA5A5A5A5);
    }
    REQUIRE(rsx_vkb_present_buffer(1)==0 && rsx_vkb_readback_center()==0xFF204080);
    sample(ATLAS+0x1000,256,180,0xFFB06010); /* actual retail interior starts at x1024 */
    surface(ATLAS,640,360,10240); clear(0xFF30A050);
    rsx_vkb_guest_read(0,ATLAS,10240,640*4,360);
    pixel(ATLAS,639,359,10240,0xFF30A050);
    pixel(ATLAS,640,359,10240,0xFF204080);
    pixel(ATLAS,1024,359,10240,0xFFB06010);
    sample(ATLAS+0x1000,256,180,0xFFB06010);
    rsx_vkb_stats s; rsx_vkb_get_stats(&s);
    REQUIRE(s.unsupported_transfer>0 && s.dropped_draws_total==0);
    rsx_vkb_shutdown(); free(vm_base);
    puts("PASS retail-shaped split NV3089 CPU copy, GPU atlas overlap, interior fallback, untouched padding");
    return 0;
}
