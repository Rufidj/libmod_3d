/* MANUAL lakes and rivers must end up in the unified field, not in separate meshes. */
#include "libmod_3d_water_field.h"
#include <stdio.h>
#include <math.h>
#define S 129
#define WS 128.0f
static float terr[S*S];
static int fails=0;
static void check(const char*w,int ok,const char*d){
    printf("  [%s] %s%s%s\n",ok?"PASS":"FAIL",w,d&&*d?" -- ":"",d?d:"");
    if(!ok)fails++;
}
int main(void){
    /* basin in the center, terrain at 10 around it */
    for(int j=0;j<S;j++)for(int i=0;i<S;i++){
        float x=(float)i-64, z=(float)j-64;
        float r=sqrtf(x*x+z*z);
        terr[j*S+i] = (r<20.0f) ? (10.0f - 12.0f*(1.0f-r/20.0f)) : 10.0f;
    }
    g3d_waterfield_init(terr,S,WS);
    g3d_waterfield_set_evaporation(0.0f);
    char buf[160];

    printf("1. fill a basin (manual lake)\n");
    int cells=g3d_waterfield_fill_basin(0.0f,0.0f,5.0f,0.0f);
    snprintf(buf,sizeof buf,"%d cells",cells);
    check("the basin fills",cells>50,buf);
    float lvl=g3d_waterfield_level_at(0.0f,0.0f);
    snprintf(buf,sizeof buf,"level=%.2f (requested 5.00)",lvl);
    check("the surface sits at the requested level",fabsf(lvl-5.0f)<0.01f,buf);

    /* the terrain outside the basin is at 10: the lake must NOT overflow */
    float out=g3d_waterfield_depth_at(WS*0.45f,0.0f);
    snprintf(buf,sizeof buf,"depth outside=%.3f",out);
    check("does not flood the high terrain around",out<0.01f,buf);

    printf("2. the maximum radius bounds the filling\n");
    g3d_waterfield_shutdown();
    g3d_waterfield_init(terr,S,WS);
    int few=g3d_waterfield_fill_basin(0.0f,0.0f,5.0f,4.0f);
    snprintf(buf,sizeof buf,"%d cells with radius 4 (before %d without limit)",few,cells);
    check("the radius limits the area",few>0&&few<cells,buf);

    printf("3. manual river bed\n");
    g3d_waterfield_shutdown();
    g3d_waterfield_init(terr,S,WS);
    /* river going down from x=-50 to x=+50 above the terrain (10) */
    float pts[]={ -50.0f, 12.0f, -30.0f,
                    0.0f, 11.0f, -30.0f,
                   50.0f, 10.5f, -30.0f };
    int rc=g3d_waterfield_add_channel(pts,3,6.0f);
    snprintf(buf,sizeof buf,"%d cells",rc);
    check("the river bed deposits water",rc>20,buf);
    float mid=g3d_waterfield_level_at(0.0f,-30.0f);
    snprintf(buf,sizeof buf,"level=%.2f (requested ~11)",mid);
    check("the surface follows the requested height",fabsf(mid-11.0f)<0.3f,buf);
    float off=g3d_waterfield_depth_at(0.0f,0.0f);
    snprintf(buf,sizeof buf,"depth 30u away from the bed=%.3f",off);
    check("does not wet outside its width",off<0.01f,buf);

    /* AUTHORED water stays where you put it: it does not give up its own volume, so
       it neither dries up nor overflows. What does flow is whatever is poured
       ON TOP -- the simulation is still alive there, it just cannot empty what the
       author placed. */
    printf("4. the placed river bed stays\n");
    float placed=g3d_waterfield_depth_at(0.0f,-30.0f);
    g3d_waterfield_settle(120.0f);
    float after=g3d_waterfield_depth_at(0.0f,-30.0f);
    snprintf(buf,sizeof buf,"%.3f -> %.3f after 2 min",placed,after);
    check("does not drain",after>placed*0.9f,buf);

    printf("5. and a strong spring on top does not overflow it\n");
    /* The surplus goes down ALONG the channel, not sideways: it is measured downstream, where
       it must rise above the placed depth. */
    const float *dd=g3d_waterfield_depth_array();
    int NN=g3d_waterfield_side()*g3d_waterfield_side();
    double v0=0; for(int i=0;i<NN;i++) v0+=dd[i];
    g3d_waterfield_add_spring(-40.0f,-30.0f,4.0f);
    g3d_waterfield_settle(25.0f);
    double v1=0; for(int i=0;i<NN;i++) v1+=dd[i];
    g3d_waterfield_settle(180.0f);
    double v2=0; for(int i=0;i<NN;i++) v2+=dd[i];
    snprintf(buf,sizeof buf,"volume %.0f -> %.0f -> %.0f (3 more min)",v0,v1,v2);
    check("reaches equilibrium instead of growing",v2<=v1*1.05+2.0,buf);
    check("and the river bed stays whole",v2>v0*0.9,buf);

    printf("\n%s (%d failure%s)\n",fails?"FAILURES":"ALL OK",fails,fails==1?"":"s");
    return fails?1:0;
}
