/* A lake placed by hand must NOT evaporate or drain away.
   When lakes were routed to the field they became subject to the simulation, and with
   the default evaporation and nothing feeding them they disappeared in a couple of
   minutes: the editor showed "Lakes: 10" and not a drop of water. Placed
   water is a boundary condition, like the sea. */
#include "libmod_3d_water_field.h"
#include <stdio.h>
#include <math.h>
#define S 161
#define WS 400.0f
static float terr[S*S];
static int fails=0;
static void check(const char*w,int ok,const char*d){
    printf("  [%s] %s%s%s\n",ok?"PASS":"FAIL",w,d&&*d?" -- ":"",d?d:""); if(!ok)fails++; }
int main(void){
    /* shallow basin within relief, like a hollow in the editor */
    for(int j=0;j<S;j++)for(int i=0;i<S;i++){
        float x=(float)i-80,z=(float)j-80,r=sqrtf(x*x+z*z);
        terr[j*S+i]=(r<28.0f)?(10.0f-9.0f*(1.0f-r/28.0f)):10.0f;
    }
    g3d_waterfield_init(terr,S,WS);
    char b[160];
    printf("1. placed lake\n");
    int cells=g3d_waterfield_fill_basin(0,0,7.0f,0.0f);
    snprintf(b,sizeof b,"%d cells",cells);
    check("it fills",cells>50,b);
    float l0=g3d_waterfield_level_at(0,0);
    snprintf(b,sizeof b,"level=%.2f",l0);
    check("at the requested level",fabsf(l0-7.0f)<0.05f,b);

    printf("2. it survives the simulation (default evaporation)\n");
    g3d_waterfield_settle(180.0f);   /* three minutes of sim */
    float l1=g3d_waterfield_level_at(0,0);
    snprintf(b,sizeof b,"level=%.2f after 180s",l1);
    check("the lake is STILL there",l1>G3D_NO_WATER_TEST&&fabsf(l1-7.0f)<0.3f,b);

    printf("3. releasing the holds does let it go\n");
    g3d_waterfield_clear_holds();
    g3d_waterfield_settle(300.0f);
    float l2=g3d_waterfield_level_at(0,0);
    snprintf(b,sizeof b,"level=%.2f",l2<G3D_NO_WATER_TEST?-99.0f:l2);
    check("without a hold it evaporates",l2<G3D_NO_WATER_TEST||l2<3.0f,b);

    printf("\n%s (%d failure%s)\n",fails?"FAILURES":"ALL OK",fails,fails==1?"":"s");
    return fails?1:0;
}
