#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <math.h>

typedef enum { ML_FRIENDLY, ML_CURIOUS, ML_GRUMPY, ML_SLEEPY, ML_ENERGETIC, ML_ROBOT, ML_COUNT } mascot_personality_t;
typedef enum { ML_NONE, ML_WINK, ML_YAWN, ML_LOOK, ML_ROLL, ML_SNEEZE, ML_HICCUP, ML_PUFF, ML_SMILE, ML_COUNT_ACTION } mascot_action_t;
typedef enum { ML_TAP, ML_PET, ML_SHAKE, ML_PICKUP } mascot_event_t;
typedef struct {
    float mood, energy, curiosity, affection, irritation, boredom;
    float gx, gy, vx, vy, idle, taps, tap_gap, next, remaining, duration;
    uint32_t rng;
    uint8_t personality, action, previous;
    bool initialized;
} mascot_life_t;
static inline float ml_clamp(float x,float lo,float hi){return fminf(hi,fmaxf(lo,x));}
static inline float ml_random(mascot_life_t *s){
    uint32_t x=s->rng?s->rng:0x9e3779b9u; x^=x<<13; x^=x>>17; x^=x<<5; s->rng=x;
    return (x>>8)*(1.f/16777216.f);
}
static inline void ml_init(mascot_life_t *s,uint32_t seed){
    *s=(mascot_life_t){.mood=.5f,.energy=.8f,.curiosity=.5f,.affection=.3f,.next=8,.tap_gap=10,.rng=seed,.initialized=true};
}
// Baseline expression is deliberately distinct from short-lived emotions.
typedef struct { float eyes, smile, curve, brow, gaze; } mascot_pose_t;
static inline mascot_pose_t ml_pose(unsigned personality) {
    static const mascot_pose_t poses[ML_COUNT]={
        {1.f,.55f,.65f,0,0},      // friendly
        {1.08f,.18f,.18f,.08f,-5}, // curious
        {.62f,0,-.8f,.55f,4},     // grumpy
        {.43f,0,0,-.12f,12},      // sleepy
        {1.12f,.72f,.95f,0,-4},   // energetic
        {.88f,0,0,0,0}           // robot
    };
    return poses[personality<ML_COUNT?personality:0];
}
static inline void ml_select(mascot_life_t *s,unsigned p) {
    s->personality=p<ML_COUNT?p:0;
    s->action=ML_NONE; s->remaining=0; s->next=p==ML_SLEEPY?2.5f:5.f;
    if(p==ML_SLEEPY) s->energy=.4f;
}
static inline void ml_event(mascot_life_t *s,mascot_event_t ev){
    s->idle=0; s->boredom=0; s->remaining=0; s->next=6;
    if(ev==ML_TAP){
        s->taps+=1; s->tap_gap=0;
        s->irritation=ml_clamp(s->irritation+(s->taps>6?.13f:0),0,1);
        s->mood=ml_clamp(s->mood+(s->taps>12?-.12f:.035f),0,1);
    }else if(ev==ML_PET){
        s->affection=ml_clamp(s->affection+.12f,0,1);
        s->mood=ml_clamp(s->mood+.18f,0,1);
        s->irritation*=.55f;
    }else if(ev==ML_SHAKE){
        s->irritation=ml_clamp(s->irritation+.18f,0,1);
        s->energy=ml_clamp(s->energy+.1f,0,1);
    }else{
        s->curiosity=ml_clamp(s->curiosity+.2f,0,1);
        s->energy=ml_clamp(s->energy+.1f,0,1);
    }
}
static inline void ml_step(mascot_life_t *s,float dt,bool active,bool down,float x,float y,float tilt_x,float tilt_y,bool low){
    dt=ml_clamp(dt,0,.1f);
    unsigned p=s->personality<ML_COUNT?s->personality:0;
    static const float baseline[]={.65f,.55f,.25f,.48f,.78f,.5f};
    static const float cadence[]={1,.7f,1.3f,1.6f,.55f,2.4f};
    s->tap_gap+=dt; s->taps=fmaxf(0,s->taps-dt*.7f);
    s->irritation=fmaxf(0,s->irritation-dt*.035f);
    s->mood+=(baseline[p]-s->mood)*dt*.025f;
    s->energy+=((low?.2f:p==ML_SLEEPY?.4f:.8f)-s->energy)*dt*.035f;
    s->curiosity+=(.5f-s->curiosity)*dt*.025f;
    s->affection+=(.3f-s->affection)*dt*.003f;
    if(!active){s->remaining=0;s->action=ML_NONE;s->next=fmaxf(s->next,4);return;}
    s->idle=down?0:s->idle+dt;
    s->boredom=ml_clamp(s->idle/90.f,0,1);
    if(down){s->remaining=0;s->action=ML_NONE;s->next=5;}
    else if(s->remaining>0){s->remaining=fmaxf(0,s->remaining-dt);}
    else if((s->next-=dt)<=0){
        unsigned a=1+(unsigned)(ml_random(s)*(ML_COUNT_ACTION-1));
        if(p==ML_SLEEPY) a=s->previous==ML_YAWN?ML_WINK:ML_YAWN;
        if(p==ML_GRUMPY && ml_random(s)<.5f)a=ML_ROLL;
        if(p==ML_CURIOUS && ml_random(s)<.55f)a=ML_LOOK;
        if(a==s->previous)a=1+a%(ML_COUNT_ACTION-1);
        s->action=s->previous=a;
        s->duration=s->remaining=a==ML_YAWN?2.3f:a==ML_WINK?.65f:1.5f;
        s->next=(8+14*ml_random(s))*cadence[p]*(1-.25f*s->boredom);
    }
    float tx=down?ml_clamp((x-240)*.17f,-29,29):tilt_x*20;
    float ty=down?ml_clamp((y-185)*.16f,-25,25):tilt_y*19;
    if(!down && s->remaining>0 && (s->action==ML_LOOK||s->action==ML_ROLL)){
        float t=s->duration-s->remaining;tx+=20*sinf(t*4);ty-=s->action==ML_ROLL?18:5;
    }
    // Critically damped-ish spring, with bounded overshoot even on a slow frame.
    s->vx+=(tx-s->gx)*dt*100; s->vy+=(ty-s->gy)*dt*100;
    float damping=expf(-dt*13);s->vx*=damping;s->vy*=damping;
    s->gx=ml_clamp(s->gx+s->vx*dt,-32,32);s->gy=ml_clamp(s->gy+s->vy*dt,-28,28);
}
