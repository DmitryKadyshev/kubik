#include "../main/face_internal.h"
#include <assert.h>
#include "../main/ui_text.h"
#include "../main/power_reaction.h"

int main(void) {
    static face_t f;
    static scene_t s;
    face_init(&f);
    f.character=CHARACTER_TESS;
    f.mascot_skin=true;
    f.mode=MODE_IDLE;
    for(int live=0;live<2;live++) {
        f.live_active=live;
        for(int rows=1;rows<=6;rows++) {
            const char *msg="One\nTwo\nThree\nFour\nFive\nSix";
            char buf[64]; strcpy(buf,msg);
            int n=1;
            for(char *p=buf;*p;p++) if(*p=='\n' && ++n>rows) {*p=0;break;}
            face_card(&f,buf);
            assert(f.card_n==rows);
            assert(face_card_rows(&f)==(rows>4?4:rows));
            f.bub_icon=BUB_CODE;
            strcpy(f.bub_text,"WRITING CODE");
            f.bub_t=1;
            f.card_t=1;
            f.mascot_scale=0;
            mascot_layout_update(&f,0);
            assert(f.mascot_scale>0 && f.mascot_scale<=1);
            assert(f.mascot_y+175*f.mascot_scale<=mascot_card_top(&f));
            scene_begin(&s,0);
            mascot_layout_draw(&f,&s);
            assert(!s.xf_on);
            draw_card(&f,&s);
            mascot_status_draw(&f,&s);
            assert(s.n<64);
            if(rows>4) {
                assert(face_card_tap(&f));
                assert(f.card_page==1);
            }
            f.card_page=0;
        }
    }
    for(int lang=0;lang<2;lang++) {
        ui_set_language((ui_language_t)lang);
        for(int id=0;id<STR_COUNT;id++) assert(str((str_id_t)id)[0]);
        int left=0,right=0;
        for(int id=STR_WORKING;id<=STR_STILL_WORKING;id++) {
            face_bubble(&f,BUB_CODE,str((str_id_t)id),-1);
            f.bub_t=1;
            scene_begin(&s,0);
            mascot_status_draw(&f,&s);
            assert(s.n>=2);
            if(id==STR_WORKING) {left=s.p[0].bx0;right=s.p[0].bx1;}
            else assert(s.p[0].bx0==left && s.p[0].bx1==right);
            if(id==STR_WORKING) assert(!strcmp(str(STR_WORKING),lang?"Работаю":"Working"));
        }
    }
    f.menu.open=true; f.menu.display=true; f.menu.k=1.f;
    for(int i=0;i<4;i++) {
        int part=-1;
        assert(face_menu_hit(&f,i%2?142:338,287,&part)==MENU_DISPLAY_LANGUAGE);
        assert(part==(i%2?0:1));
        ui_set_language((ui_language_t)part);
        assert(!strcmp(str(STR_WORKING),part?"Работаю":"Working"));
    }
    int ota_part=-1;
    assert(face_menu_hit(&f,138,428,&ota_part)==MENU_DISPLAY_BACK);
    assert(face_menu_hit(&f,342,428,&ota_part)==MENU_DISPLAY_OTA);
    power_reaction_state_t p={0};
    assert(!power_reaction_step(&p,0,true,false,true,80,false));
    assert(!power_reaction_step(&p,500,true,false,true,80,false));
    assert(!power_reaction_step(&p,1000,true,true,true,80,true));
    assert(power_reaction_step(&p,1500,true,true,true,80,true)==POWER_REACT_PLUG);
    assert(!power_reaction_step(&p,2000,false,false,true,80,false));
    assert(!power_reaction_step(&p,2500,true,true,true,100,false));
    assert(!power_reaction_step(&p,3000,true,true,true,100,false));
    assert(power_reaction_step(&p,3500,true,true,true,100,false)==POWER_REACT_FULL);
    assert(!power_reaction_step(&p,4000,true,true,true,100,false));
    assert(!power_reaction_step(&p,4500,true,false,true,100,false));
    assert(power_reaction_step(&p,5000,true,false,true,100,false)==POWER_REACT_UNPLUG);
    f.menu.open=false; f.menu.k=0; f.mode=MODE_IDLE; f.emotion=EMO_NEUTRAL;
    for(int event=POWER_REACT_PLUG;event<=POWER_REACT_FULL;event++){
        f.power_reaction=event; f.power_reaction_t=1.f;
        scene_begin(&s,0);
        mascot_layout_draw(&f,&s);
        assert(s.n>5 && s.n<64);
    }
    assert(ml_pose(ML_SLEEPY).eyes<.5f && ml_pose(ML_SLEEPY).smile==0);
    assert(ml_pose(ML_GRUMPY).curve<0 && ml_pose(ML_FRIENDLY).curve>0);
    assert(ml_pose(ML_ROBOT).curve==0 && ml_pose(ML_ENERGETIC).eyes>1);
    mascot_life_t life;
    ml_init(&life,123);
    for(int i=0;i<20;i++) ml_event(&life,ML_TAP);
    assert(life.irritation>.8f && life.mood<.3f);
    ml_event(&life,ML_PET);
    assert(life.affection>.3f && life.irritation<.6f);
    for(int i=0;i<120;i++) ml_step(&life,.016f,true,true,440,185,0,0,false);
    assert(life.gx>20 && life.gx<=32);
    for(int i=0;i<180;i++) ml_step(&life,.016f,true,false,0,0,0,0,false);
    assert(fabsf(life.gx)<1);
    for(int personality=0;personality<ML_COUNT;personality++){
        life.personality=personality;
        life.next=0;
        ml_step(&life,.016f,true,false,0,0,0,0,false);
        assert(life.action>ML_NONE && life.action<ML_COUNT_ACTION);
        ml_step(&life,.016f,false,false,0,0,0,0,false);
        assert(life.action==ML_NONE && life.remaining==0);
    }
    f.power_reaction_t=0; f.live_active=false; f.card_n=0;
    f.life=life; f.mode=MODE_IDLE; f.emotion=EMO_NEUTRAL;
    for(int action=1;action<ML_COUNT_ACTION;action++){
        f.life.action=action;f.life.duration=2;f.life.remaining=1;
        scene_begin(&s,0); mascot_layout_draw(&f,&s);
        assert(s.n>5 && s.n<64);
    }
    ui_set_language(UI_LANG_EN);
    puts("Mascot layout: 12 card layouts, pagination and EN/RU strings OK");
    return 0;
}
