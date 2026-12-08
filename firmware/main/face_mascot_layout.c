// Adaptive Mascot layout; geometry only, no additional framebuffer.
#include "face_internal.h"

static bool header_active(const face_t *f) {
    return (f->bub_icon && f->bub_icon != BUB_NO_WIFI && f->bub_icon != BUB_NO_SERVER) || f->live_active || f->cron_k>.01f ||
           f->charging || f->battery_low;
}

void mascot_layout_update(face_t *f, float dt) {
    // All face primitives fit in design y=16..366, including the dizzy and
    // offline poses. Leave a permanent margin for the rounded display.
    float top=header_active(f)?96.f:16.f;
    float bottom=380.f;
    if(f->card_n) bottom=fminf(bottom,mascot_card_top(f)-12.f);
    else if(f->live_active) bottom=388.f;
    if(f->journal.overlay && f->journal.count && !f->card_n)
        bottom=fminf(bottom,f->live_active?272.f:358.f);
    float scale=clampf((bottom-top)/350.f,.18f,1.f);
    float y=(top+bottom)*.5f;
    if(f->mascot_scale<=0){
        f->mascot_scale=scale;
        f->mascot_y=y;
        return;
    }
    // A fast eased transition; ~300 ms to settle. Shrink before the card
    // becomes opaque, expand smoothly after the card disappears.
    float k=1.f-expf(-dt*12.f);
    f->mascot_scale+=(scale-f->mascot_scale)*k;
    f->mascot_y+=(y-f->mascot_y)*k;
}

void mascot_layout_draw(face_t *f, scene_t *s) {
    if(f->mascot_scale<=0) mascot_layout_update(f,0);
    scene_xform(s,240,191,240,f->mascot_y,f->mascot_scale,0);
    face_mascot_draw(f,s);
    scene_xform_off(s);
}

void mascot_status_draw(face_t *f, scene_t *s) {
    if(!f->bub_icon || f->bub_icon==BUB_NO_WIFI || f->bub_icon==BUB_NO_SERVER) return;
    float a=clampf(f->bub_t/.2f,0,1);
    if(f->bub_left>0) a*=clampf(f->bub_left/.35f,0,1);
    if(a<.01f) return;
    char line[sizeof f->bub_text+4];
    size_t n=strlen(f->bub_text);
    if(label_width(TXT_BUBBLE,f->bub_text)>252.f)
        n=label_prefix(TXT_BUBBLE,f->bub_text,sizeof line-4,252.f,"...");
    memcpy(line,f->bub_text,n);
    line[n]=0;
    if(f->bub_text[n]) strcat(line,"...");
    float tw=label_width(TXT_BUBBLE,line);
    float hw=tw>0?(tw+58.f)*.5f:24.f;
    hw=fminf(hw,155.f);
    float x=240-hw+24;
    uint32_t bg=0x352841;
    if(f->bub_icon==BUB_OK) bg=0x293832;
    else if(f->bub_icon==BUB_ERROR) bg=0x422B3B;
    else if(f->bub_icon==BUB_NOT_HEARD || f->bub_icon==BUB_BUSY) bg=0x40313C;
    sc_rbox(s,240,44,hw,24,24,0,bg,a);
    draw_mascot_bubble_icon(s,f->bub_icon,x,44,18,f->bub_t,a);
    if(tw>0) sc_label(s,TXT_BUBBLE,line,x+24,44,-1,0xF3EDF9,a);
}
