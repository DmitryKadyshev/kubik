#include "../main/face_internal.h"
#include <assert.h>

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
    puts("Mascot layout: 12 card layouts and pagination OK");
    return 0;
}
