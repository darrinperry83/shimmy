#include "screen.h"
#include <assert.h>
#include <stdio.h>
static struct rd_screen s;
#define WRITE(text) rd_screen_write(&s,text,sizeof(text)-1)
int main(void){
 rd_screen_init(&s,5,3);WRITE("abcde");assert(s.y==0&&s.x==4&&s.wrap);
 WRITE("f\r\n12345\r\n!");assert(s.cells[0][0].ch=='f'&&s.cells[1][0].ch=='1'&&s.cells[2][0].ch=='!');
 WRITE("\033[1;2Hxy\033[");WRITE("K");assert(s.x==3&&s.y==0&&s.cells[0][3].ch==' ');
 WRITE("\033[2J\033[Habc\bX");assert(s.cells[0][2].ch=='X'&&s.cells[1][0].ch==' ');
 WRITE("\033[31mR\033[0m");assert(s.cells[0][3].fg==1&&s.fg==7);
 WRITE("\033]title\007Z");assert(s.cells[0][4].ch=='Z');
 WRITE("\033[?25l");assert(!s.cursor);
 for(unsigned i=0;i<100000;i++)rd_screen_byte(&s,(unsigned char)(i*43));
 assert(s.x<s.cols&&s.y<s.rows&&s.count<=16);puts("TTY_SCREEN_PARSER_PASS");return 0;
}
