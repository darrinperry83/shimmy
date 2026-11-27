/* Small bounded VT screen for the native boot console. XNU's tty supplies echo
 * and line editing; this code only interprets the application's output bytes. */
#ifndef RD_TTY_SCREEN_H
#define RD_TTY_SCREEN_H
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define RD_SCREEN_COLS 256
#define RD_SCREEN_ROWS 128
struct rd_cell {unsigned char ch,fg,bg;};
struct rd_screen {unsigned cols,rows,x,y,saved_x,saved_y,top,bottom,state,count,param[16];
    bool private,wrap,cursor;unsigned char fg,bg;struct rd_cell cells[RD_SCREEN_ROWS][RD_SCREEN_COLS];};
static void rd_screen_erase(struct rd_screen *s,unsigned y,unsigned first,unsigned last)
{for(unsigned x=first;x<last;x++)s->cells[y][x]=(struct rd_cell){' ',s->fg,s->bg};}
static void rd_screen_init(struct rd_screen *s,unsigned cols,unsigned rows)
{memset(s,0,sizeof(*s));s->cols=cols>RD_SCREEN_COLS?RD_SCREEN_COLS:cols?cols:1;s->rows=rows>RD_SCREEN_ROWS?RD_SCREEN_ROWS:rows?rows:1;
 s->bottom=s->rows-1;s->cursor=true;s->fg=7;s->bg=16;for(unsigned y=0;y<s->rows;y++)rd_screen_erase(s,y,0,s->cols);}
static void rd_screen_down(struct rd_screen *s)
{if(s->y==s->bottom){for(unsigned y=s->top;y<s->bottom;y++)memcpy(s->cells[y],s->cells[y+1],sizeof(s->cells[y]));rd_screen_erase(s,s->bottom,0,s->cols);}
 else if(s->y+1<s->rows)s->y++;}
static unsigned rd_screen_arg(struct rd_screen *s,unsigned i,unsigned fallback)
{return i<s->count&&s->param[i]?s->param[i]:fallback;}
static void rd_screen_csi(struct rd_screen *s,unsigned char ch)
{
 unsigned n=rd_screen_arg(s,0,1);s->wrap=false;
 switch(ch){
 case 'A':s->y=n>s->y?0:s->y-n;break;case 'B':s->y=n>=s->rows-s->y?s->rows-1:s->y+n;break;
 case 'C':s->x=n>=s->cols-s->x?s->cols-1:s->x+n;break;case 'D':s->x=n>s->x?0:s->x-n;break;
 case 'G':s->x=n>s->cols?s->cols-1:n-1;break;
 case 'H':case 'f':{unsigned row=rd_screen_arg(s,0,1),col=rd_screen_arg(s,1,1);s->y=row>s->rows?s->rows-1:row-1;s->x=col>s->cols?s->cols-1:col-1;break;}
 case 'J':if(s->param[0]==2||s->param[0]==3){for(unsigned y=0;y<s->rows;y++)rd_screen_erase(s,y,0,s->cols);}
  else if(s->param[0]==1){for(unsigned y=0;y<s->y;y++)rd_screen_erase(s,y,0,s->cols);rd_screen_erase(s,s->y,0,s->x+1);}
  else if(!s->param[0]){rd_screen_erase(s,s->y,s->x,s->cols);for(unsigned y=s->y+1;y<s->rows;y++)rd_screen_erase(s,y,0,s->cols);}break;
 case 'K':if(s->param[0]==2)rd_screen_erase(s,s->y,0,s->cols);else if(s->param[0]==1)rd_screen_erase(s,s->y,0,s->x+1);else if(!s->param[0])rd_screen_erase(s,s->y,s->x,s->cols);break;
 case 'm':for(unsigned i=0;i<s->count;i++){unsigned p=s->param[i];if(!p){s->fg=7;s->bg=16;}else if(p>=30&&p<=37)s->fg=p-30;
  else if(p>=40&&p<=47)s->bg=p-40;else if(p>=90&&p<=97)s->fg=p-90+8;else if(p>=100&&p<=107)s->bg=p-100+8;
  else if(p==39)s->fg=7;else if(p==49)s->bg=16;else if(p==1&&s->fg<8)s->fg+=8;else if(p==22&&s->fg>=8)s->fg-=8;}break;
 case 's':s->saved_x=s->x;s->saved_y=s->y;break;
 case 'u':s->x=s->saved_x;s->y=s->saved_y;break;
 case 'h':case 'l':if(s->private&&s->param[0]==25)s->cursor=ch=='h';break;
 case 'r':{unsigned top=rd_screen_arg(s,0,1),bottom=rd_screen_arg(s,1,s->rows);if(top<bottom&&bottom<=s->rows){s->top=top-1;s->bottom=bottom-1;s->x=0;s->y=0;}break;}
 default:break;
 }
}
static void rd_screen_byte(struct rd_screen *s,unsigned char ch)
{
 if(s->state==3){if(ch==7)s->state=0;else if(ch==27)s->state=4;return;}
 if(s->state==4){s->state=ch=='\\'?0:3;return;}
 if(s->state==1){s->state=0;
  if(ch=='['){s->state=2;s->count=1;s->private=false;memset(s->param,0,sizeof(s->param));}
  else if(ch==']')s->state=3;else if(ch=='7'){s->saved_x=s->x;s->saved_y=s->y;}
  else if(ch=='8'){s->x=s->saved_x;s->y=s->saved_y;}else if(ch=='c')rd_screen_init(s,s->cols,s->rows);return;}
 if(s->state==2){if(ch=='?'&&s->count==1&&!s->param[0]){s->private=true;return;}
  if(ch>='0'&&ch<='9'){unsigned *p=&s->param[s->count-1];*p=*p>999?9999:*p*10+ch-'0';return;}
  if(ch==';'){if(s->count<16)s->count++;else s->state=5;return;}
  if(ch>=0x40&&ch<=0x7e){rd_screen_csi(s,ch);s->state=0;}else if(ch==27)s->state=1;return;}
 if(s->state==5){if(ch>=0x40&&ch<=0x7e)s->state=0;else if(ch==27)s->state=1;return;}
 if(ch==27){s->state=1;return;}if(ch=='\r'){s->x=0;s->wrap=false;return;}
 if(ch=='\n'){rd_screen_down(s);s->wrap=false;return;}if(ch==8){if(s->x)s->x--;s->wrap=false;return;}
 if(ch==9){unsigned next=(s->x+8)&~7U;s->x=next<s->cols?next:s->cols-1;s->wrap=false;return;}
 if(ch<32||ch==127||(ch&0xc0)==0x80)return;if(ch>=128)ch='?';
 if(s->wrap){s->x=0;rd_screen_down(s);s->wrap=false;}
 s->cells[s->y][s->x]=(struct rd_cell){ch,s->fg,s->bg};if(s->x+1==s->cols)s->wrap=true;else s->x++;
}
static void rd_screen_write(struct rd_screen *s,const char *bytes,size_t count)
{for(size_t i=0;i<count;i++)rd_screen_byte(s,(unsigned char)bytes[i]);}
#endif
