// Full-screen mascot skin. Native scene primitives only; no sprite/video buffers.
#include "face_internal.h"
#include "power_reaction.h"

#define BG 0x170F20u
#define WHITE 0xFFF4FAu
#define IRIS 0x7651A9u
#define INK 0x25172Fu
#define PINK 0xFF91ADu
#define GOLD 0xFFD36Eu

static void mascot_eye(scene_t *s, float x, float y, float open, float happy,
                       float gx, float gy, float size, bool love) {
    float w = 65 * size, h = 79 * size * open;
    if (love && open > .65f) {
        sc_heart(s, x, y, 112 * size, 0, PINK, 1);
        sc_circle(s, x-18, y-20, 7, WHITE, 1);
        return;
    }
    if (open < .12f || happy > .85f) {
        sc_arc(s, x, y + (happy > .85f ? 31 : -22), 49 * size,
               .95f, 14, happy > .85f ? PI : 0, WHITE, 1);
        return;
    }
    prim_t *eye = sc_rbox(s, x, y, w, h, fminf(w,h)*.88f, 0, WHITE, 1);
    float px=x+gx, py=y+gy;
    prim_t *iris=sc_rbox(s, px, py+4, 43*size, 55*size, 39*size, 0, IRIS, 1);
    pr_clip(s, iris, eye);
    prim_t *pupil=sc_rbox(s, px, py-5, 33*size, 43*size, 31*size, 0, INK, 1);
    pr_clip(s, pupil, eye);
    pr_clip(s, sc_circle(s, px-14*size, py-24*size, 11*size, WHITE, 1), eye);
    pr_clip(s, sc_circle(s, px+18*size, py+23*size, 5*size, WHITE, .8f), eye);
}

// A bounded spiral (12 segments per eye); no textures or heap allocation.
static void dizzy_eye(scene_t *s, float x, float y, float phase) {
    sc_circle(s,x,y,66,WHITE,1);
    float px=x, py=y;
    for (int i=1;i<=12;i++) {
        float a=phase+i*.94f, r=3.f+i*3.8f;
        float nx=x+cosf(a)*r, ny=y+sinf(a)*r;
        sc_capsule(s,px,py,nx,ny,8,IRIS,1);
        px=nx; py=ny;
    }
}

static void mascot_dizzy(face_t *f, scene_t *s) {
    float k=clampf(f->dizzy_t/3.f,0,1);
    float phase=f->t*7;
    float dx=12*k*sinf(phase), dy=7*k*cosf(phase);
    dizzy_eye(s,137+dx,185+dy,phase);
    dizzy_eye(s,343+dx,185-dy,-phase);
    sc_arc(s,137+dx,107+dy,38,.78f,12,PI-.25f,PINK,1);
    sc_arc(s,343+dx,107-dy,38,.78f,12,PI+.25f,PINK,1);
    for(int i=0;i<4;i++){
        float x=192+i*24+dx*.5f;
        sc_capsule(s,x,310+((i&1)?8:-8),x+24,310+((i&1)?-8:8),9,PINK,1);
    }
    for(int i=0;i<3;i++){
        float a=phase*.6f+i*2.0944f;
        sc_circle(s,240+112*cosf(a),45+14*sinf(a),5,GOLD,.85f);
    }
}

static void power_spark(scene_t *s,float x,float y,float r,float a) {
    sc_capsule(s,x-r,y,x+r,y,4,0xE7B8FF,a);
    sc_capsule(s,x,y-r,x,y+r,4,0xE7B8FF,a);
}
static void mascot_power_draw(face_t *f,scene_t *s) {
    int event=f->power_reaction;
    float duration=event==POWER_REACT_PLUG?2.5f:event==POWER_REACT_FULL?3.f:1.5f;
    float t=duration-f->power_reaction_t;
    float a=clampf(f->power_reaction_t/.25f,0,1);
    float y=event==POWER_REACT_PLUG?-14.f*fabsf(sinf(t*7.f))*expf(-t):0;
    float dx=event==POWER_REACT_UNPLUG?9.f*sinf(t*28.f)*expf(-t*4.f):0;
    s->bg=rgb565(BG);
    for(int i=0;i<2;i++) {
        float x=(i?343:137)+dx;
        if(event==POWER_REACT_FULL) {
            sc_arc(s,x,208,52,.95f,14,PI,WHITE,1);
        } else if(event==POWER_REACT_PLUG) {
            float pulse=.5f+.5f*sinf(t*8.f);
            sc_rbox(s,x,185+y,72,86,62,0,0x7651A9,1);
            sc_rbox(s,x,185+y,64,78,56,0,0xFFF4FA,1);
            sc_capsule(s,x+10,140+y,x-20,185+y,19,0xA56FE0,1);
            sc_capsule(s,x-20,185+y,x+18,185+y,19,0xA56FE0,1);
            sc_capsule(s,x+18,185+y,x-10,230+y,19,0xFF91AD,1);
            sc_ring(s,x,185+y,87,3,0xB89AF3,a*(.25f+.45f*pulse));
        } else {
            sc_rbox(s,x,185,69,84,60,0,WHITE,1);
            sc_circle(s,x,185,18,IRIS,1);
            sc_circle(s,x,185,10,INK,1);
            sc_circle(s,x-4,180,4,WHITE,1);
        }
        sc_arc(s,x,105+y,36,.78f,12,PI,PINK,1);
    }
    if(event==POWER_REACT_UNPLUG) {
        sc_circle(s,240+dx,310,25,0xA94465,1);
        sc_circle(s,240+dx,318,12,PINK,1);
    } else {
        sc_arc(s,240,278+y,49,1.05f,14,0,PINK,1);
        for(int i=0;i<5;i++) {
            float phase=t*2.7f+i*1.2566f;
            float x=240+156*cosf(phase), sy=185+130*sinf(phase);
            power_spark(s,x,sy,7+4*sinf(t*5+i),a*(.55f+.45f*sinf(t*6+i)));
        }
    }
}

static bool show_overlay(const face_t *f) {
    bool visible=f->mode==MODE_IDLE || f->mode==MODE_OFFLINE || f->mode==MODE_SPEAKING;
    return f->mascot_overlay.active && visible && !f->rub_in.down && !f->card_n;
}

void face_mascot_draw(face_t *f, scene_t *s) {
    const float *v=f->cur.v;
    const mascot_overlay_t *o=&f->mascot_overlay;
    bool external=show_overlay(f);
    emotion_t emotion=external && o->emotion>=0?(emotion_t)o->emotion:f->emotion;
    const bool sleep=f->mode==MODE_SLEEP || (emotion==EMO_SLEEPY && f->mode!=MODE_SPEAKING);
    const bool thinking=f->mode==MODE_THINKING || emotion==EMO_THINKING;
    const bool listening=f->mode==MODE_LISTENING;
    const bool speaking=f->mode==MODE_SPEAKING;
    const bool offline=f->mode==MODE_OFFLINE && !external;
    if(f->power_reaction_t>0 && !sleep && !listening && !speaking && !thinking) {
        mascot_power_draw(f,s); return;
    }
    // Offline has priority over stale speech/emotion state. Use an unmistakable
    // X___X silhouette, not the normal sad expression.
    if (offline) {
        s->bg=rgb565(BG);
        const uint32_t muted=0x9D8FAFu;
        for (int i=0;i<2;i++) {
            float x=i?343:137;
            sc_capsule(s,x-42,143,x+42,227,19,muted,1);
            sc_capsule(s,x+42,143,x-42,227,19,muted,1);
        }
        sc_capsule(s,183,310,297,310,13,muted,1);
        // Slow status pulse, without blinking the entire face.
        if (f->offline_icon == BUB_NO_SERVER)
            { // Icon overlays ignore scene transforms, so use native shapes.
            sc_rbox(s,220,76,12,10,3,0,0xE8A1B8,1);
            sc_rbox(s,260,76,12,10,3,0,0xE8A1B8,1);
            sc_capsule(s,232,69,238,69,5,0xE8A1B8,1);
            sc_capsule(s,232,83,238,83,5,0xE8A1B8,1);
            sc_capsule(s,239,58,250,94,5,0xE8A1B8,1);
        }
        else {
            draw_wifi(s,240,76,0xE8A1B8,.8f+.2f*sinf(f->t*2),0);
            sc_capsule(s,211,45,269,103,7,0xE8A1B8,1);
        }
        return;
    }
    if (!sleep && !listening && !speaking && !thinking &&
        (f->dizzy_t > 0 || emotion == EMO_DIZZY)) {
        s->bg=rgb565(BG);
        mascot_dizzy(f,s);
        return;
    }
    const bool love=emotion==EMO_LOVE && !sleep;
    float y=clampf(f->hop*.18f,-8,8)+2*sinf(f->t*2);
    // Keep the bottom 100 px available to the standard card/live overlays.
    float ey=185+y, my=310+y;
    float gx=clampf(v[P_LOOKX]*.55f,-21,21), gy=clampf(v[P_LOOKY]*.55f,-20,20);
    float happy=clampf(v[P_SMILE],0,1);
    float open_l=1-clampf(fmaxf(f->blink,v[P_LTL]),0,1);
    float open_r=1-clampf(fmaxf(f->blink,v[P_LTR]),0,1);
    if (sleep) {open_l=open_r=0;happy=0;}
    float size=clampf(v[P_EH]/72.f,.8f,1.12f);
    // Only the active conversation gets task-specific expressions.
    // Background jobs retain the calm face and the independent status header.
    float focus=0;
    if(f->mode==MODE_THINKING && !sleep) {
        switch(f->bub_icon) {
        case BUB_CODE: gx=17*sinf(f->t*2.2f); gy=-7; focus=.14f; break;
        case BUB_TOOL: case BUB_BUILD: focus=.22f; gy=7; break;
        case BUB_WEB: gx=16*sinf(f->t*1.7f); gy=-12; size=1.08f; break;
        case BUB_DEPLOY: happy=fmaxf(happy,.72f); gy=-14; break;
        case BUB_COMPACT: focus=.32f; break;
        case BUB_BUSY: gy=-18; focus=.10f; break;
        default: break;
        }
        open_l*=1-focus;
        open_r*=1-focus;
    }
    const mascot_life_t *life=&f->life;
    bool living=(f->mode==MODE_IDLE || external) && !sleep && !f->card_n && life->initialized;
    float micro=living&&life->remaining>0?sinf(PI*clampf(1-life->remaining/life->duration,0,1)):0;
    float life_round=0, life_mouth=0, life_curve=0;
    bool baseline=false;
    float baseline_curve=0;
    if(living) {
        gx=life->gx; gy=life->gy;
        if(emotion==EMO_NEUTRAL) {
            mascot_pose_t pose=ml_pose(life->personality);
            baseline=true;
            baseline_curve=pose.curve;
            happy=clampf(pose.smile+.18f*(life->mood-.5f)-.3f*life->irritation,0,.8f);
            life_curve=.3f*(life->mood-.5f)-.4f*life->irritation;
            focus+=pose.brow+.23f*life->irritation;
            open_l=clampf(open_l*pose.eyes,0,1);
            open_r=clampf(open_r*pose.eyes,0,1);
            gy=clampf(gy+pose.gaze,-25,25);
            if(life->remaining>0) switch(life->action){
            case ML_WINK: open_l*=1-micro; break;
            case ML_YAWN: open_l*=1-.8f*micro;open_r*=1-.8f*micro;life_round=.9f*micro;break;
            case ML_SNEEZE: open_l*=1-micro;open_r*=1-micro;life_mouth=.75f*micro;y+=4*sinf(f->t*25)*micro;break;
            case ML_HICCUP: life_round=.7f*micro; y-=6*micro;break;
            case ML_PUFF: life_round=.45f*micro;break;
            case ML_SMILE: happy=fmaxf(happy,.95f*micro);life_curve=micro;break;
            default: break;
            }
        }
        // Eyes converge towards a finger between the two eyes.
        if(f->rub_in.down) {
            float local_x=240+(f->rub_in.x-240)/fmaxf(.18f,f->mascot_scale);
            if(fabsf(local_x-240)<45) gx*=.5f;
        }
    }
    if(external) {
        float m=sinf(PI*clampf(o->phase,0,1));
        if(o->gaze>=0){gx=o->gaze==1?-27:o->gaze==2?27:0;gy=o->gaze==3?-23:o->gaze==4?23:0;}
        switch(o->action){
        case ML_WINK: open_l*=1-m;break;
        case ML_YAWN: open_l*=1-.8f*m;open_r*=1-.8f*m;life_round=.9f*m;break;
        case ML_LOOK: gx=25*sinf(o->phase*2*PI);break;
        case ML_ROLL: gx=22*sinf(o->phase*2*PI);gy=-20*m;break;
        case ML_SNEEZE: open_l*=1-m;open_r*=1-m;life_mouth=.75f*m;y+=4*sinf(f->t*25)*m;break;
        case ML_HICCUP: life_round=.7f*m;y-=6*m;break;
        case ML_PUFF: life_round=.45f*m;break;
        case ML_SMILE: happy=fmaxf(happy,.95f*m);life_curve=m;break;
        default: break;
        }
    }
    ey=185+y;my=310+y;
    s->bg=rgb565(BG);
    // Brows follow emotional tilt; pink strokes are deliberately broad for distance readability.
    for(int i=0;i<2;i++){
        float x=i?343:137, sign=i?1:-1;
        float tilt=(v[i?P_LAR:P_LAL]+focus)*sign;
        float by=79+y+(thinking && i==0?13:0);
        sc_arc(s,x,by+31,38,.78f,12,PI+tilt,PINK,sleep?.5f:1);
    }
    float converge=living&&f->rub_in.down?12*clampf(1-fabsf(f->rub_in.x-240)/80,0,1):0;
    mascot_eye(s,137,ey,open_l,happy,gx+converge,gy,size,love);
    mascot_eye(s,343,ey,open_r,happy,gx-converge,gy,size,love);
    float blush=clampf(.35f+v[P_CHEEK]*.6f,0,1);
    for(int side=0;side<2;side++) for(int i=0;i<3;i++){
        float x=(side?372:70)+i*13;
        sc_capsule(s,x-5,269+y+7,x+5,269+y-7,7,PINK,blush);
    }
    float talk=clampf(f->talk_open,0,1);
    float mouth=clampf(speaking?talk:v[P_MOPEN],0,1);
    float round=clampf(v[P_MO],0,1);
    if(baseline && !speaking) { mouth=0; round=0; }
    if(living) { mouth=fmaxf(mouth,life_mouth); round=fmaxf(round,life_round); }
    if(sleep) {mouth=0;round=.28f+.14f*sinf(f->t*2);}
    if(listening) round=.18f+.36f*f->listen_lvl;
    if(round>.16f && (!speaking || talk<.12f)){
        float r=10+20*round;
        sc_circle(s,240,my,r,0xA94465,1);
        sc_circle(s,240,my+r*.28f,r*.56f,PINK,1);
    }else if(mouth>.09f){
        float hw=38+25*mouth,hh=5+38*mouth;
        prim_t *m=sc_rbox(s,240,my,hw,hh,fminf(hw,hh)*.8f,0,0xA94465,1);
        pr_clip(s,sc_rbox(s,240,my+hh*.6f,hw*.76f,hh*.55f,hh*.5f,0,PINK,1),m);
    }else{
        float curve=clampf((baseline?baseline_curve:v[P_MCURVE])+life_curve,-1,1);
        if(baseline && fabsf(curve)<.18f) sc_capsule(s,211,my,269,my,10,PINK,1);
        else sc_arc(s,240,my+(curve>=0?-24:24),35,.65f+fabsf(curve)*.4f,10,curve>=0?0:PI,PINK,1);
    }
    if(living && life->action==ML_PUFF && micro>0) {
        sc_circle(s,83,268+y,13*micro,PINK,.45f*micro);
        sc_circle(s,397,268+y,13*micro,PINK,.45f*micro);
    }
    if(listening){
        for(int i=0;i<3;i++){
            float a=.4f+.6f*clampf(f->listen_lvl*(i+1),0,1);
            sc_arc(s,45,ey,15+i*11,.66f,5,PI*.5f,0xAE9CFF,a);
            sc_arc(s,435,ey,15+i*11,.66f,5,-PI*.5f,0xAE9CFF,a);
        }
    }else if(thinking){
        for(int i=0;i<3;i++)sc_circle(s,216+i*24,43,5,0xAE9CFF,.45f+.55f*(.5f+.5f*sinf(f->t*5-i)));
    }else if(sleep){
        // Use shape primitives so the sleep glyph follows the face transform.
        for(int i=0;i<2;i++) {
            float x=365+i*33, z=15+i*4, y0=55-i*12;
            sc_capsule(s,x-z,y0-z,x+z,y0-z,5,0xAE9CFF,.7f);
            sc_capsule(s,x+z,y0-z,x-z,y0+z,5,0xAE9CFF,.7f);
            sc_capsule(s,x-z,y0+z,x+z,y0+z,5,0xAE9CFF,.7f);
        }
    }else if(happy>.6f || emotion==EMO_SURPRISED){
        for(int i=0;i<3;i++)sc_capsule(s,390+i*12,56+i*8,397+i*14,40+i*6,7,GOLD,1);
    }
}
