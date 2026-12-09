#include "../main/face_internal.h"
#include <assert.h>
#include "../main/ui_text.h"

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
    ui_set_language(UI_LANG_EN);
    puts("Mascot layout: 12 card layouts, pagination and EN/RU strings OK");
    return 0;
}
