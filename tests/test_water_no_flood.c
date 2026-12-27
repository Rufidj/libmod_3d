/* WATER CANNOT GROW WITHOUT LIMIT.
   Making placed water replenish itself every step turned it into an endless
   source: the lake overflowed, the replenishment replaced what had left, and the
   downstream water grew unchecked until it flooded the map. And on the other hand the
   editor rebuilds its water on every edit, so one spring per
   rebuild piled up just the same. Both things are measured here. */
#include "libmod_3d_water_field.h"
#include <stdio.h>
#include <math.h>
#define S 161
#define WS 400.0f
static float terr[S*S];
static int fails=0;
static void check(const char*w,int ok,const char*d){
    printf("  [%s] %s%s%s\n",ok?"PASS":"FAIL",w,d&&*d?" -- ":"",d?d:""); if(!ok)fails++; }
static double volume(void){
    const float*d=g3d_waterfield_depth_array(); double v=0;
    for(int i=0;i<S*S;i++) v+=d[i]; return v;
}
int main(void){
    char b[200];
    /* basin on a hillside: the lake overflows on the low side */
    for(int j=0;j<S;j++)for(int i=0;i<S;i++){
        float u=(float)i/(S-1);
        float h=30.0f-25.0f*u;
        float x=(float)i-60,z=(float)j-80,r=sqrtf(x*x+z*z);
        if(r<22.0f) h-=8.0f*(1.0f-r/22.0f);
        terr[j*S+i]=h;
    }
    g3d_waterfield_init(terr,S,WS);

    printf("1. a lake placed on a hillside does not flood the map\n");
    g3d_waterfield_fill_basin(-50.0f, 0.0f, 16.0f, 45.0f);
    g3d_waterfield_settle(60.0f);
    double v1=volume();
    g3d_waterfield_settle(240.0f);      /* four more minutes */
    double v2=volume();
    snprintf(b,sizeof b,"volume %.0f -> %.0f after 4 more min",v1,v2);
    check("volume does not grow unchecked", v2 <= v1*1.10 + 5.0, b);
    check("and the lake still exists", v2 > 1.0, "");

    /* THE GAME MODE CASE. The editor rebuilds its water on every edit, so
       a slow accumulation goes unnoticed; the engine lets it run for
       minutes and it overflows. A placed river has a spring at its head, so
       there is constant inflow: an equilibrium must exist. */
    printf("2. a fed river reaches equilibrium, it does not grow forever\n");
    g3d_waterfield_shutdown();
    g3d_waterfield_init(terr,S,WS);
    {
        /* Width and layout like the ones the real editor generates. */
        float pts[]={ -180.0f, 30.2f, -170.0f,  -60.0f, 22.7f, -120.0f,
                        20.0f, 17.0f,  -60.0f };
        g3d_waterfield_add_channel(pts,3,11.4f);
    }
    g3d_waterfield_settle(120.0f);
    double r1=volume();
    g3d_waterfield_settle(300.0f);      /* five more minutes of play */
    double r2=volume();
    snprintf(b,sizeof b,"volume %.0f -> %.0f after 5 more min",r1,r2);
    check("the river does not grow", r2 <= r1*1.05 + 5.0, b);
    /* And above all: it does NOT dry up. A placed river stays where you put it. */
    snprintf(b,sizeof b,"final volume %.0f (initial %.0f)",r2,r1);
    check("the river is still there after 7 minutes", r2 > r1*0.7, b);

    printf("3. rebuilding the water does not pile up springs\n");
    g3d_waterfield_shutdown();
    g3d_waterfield_init(terr,S,WS);
    for(int rebuild=0; rebuild<12; rebuild++){
        g3d_waterfield_clear_springs_tagged(1);       /* as g3d_flow_clear does */
        g3d_waterfield_add_spring_tagged(-20.0f,0.0f,3.0f,1);
    }
    snprintf(b,sizeof b,"%d springs after 12 rebuilds",
             g3d_waterfield_spring_count());
    check("only one remains", g3d_waterfield_spring_count()==1, b);

    printf("4. tags do not overwrite each other\n");
    g3d_waterfield_add_spring(50.0f, 0.0f, 1.0f);     /* the user's, tag 0 */
    g3d_waterfield_clear_springs_tagged(1);
    snprintf(b,sizeof b,"%d springs",g3d_waterfield_spring_count());
    check("removing the waterfall ones keeps the user's",
          g3d_waterfield_spring_count()==1, b);

    printf("\n%s (%d failure%s)\n",fails?"FAILURES":"ALL OK",fails,fails==1?"":"s");
    return fails?1:0;
}
