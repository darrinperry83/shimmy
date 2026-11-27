#include "keyboard.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
int main(void){struct rd_keyboard k={0};char bytes[8]={0};
 assert(rd_keyboard_key(&k,4,1,bytes)==1&&bytes[0]=='a');
 assert(rd_keyboard_key(&k,225,1,bytes)==0&&rd_keyboard_key(&k,4,1,bytes)==1&&bytes[0]=='A');
 rd_keyboard_key(&k,225,0,bytes);rd_keyboard_key(&k,224,1,bytes);assert(rd_keyboard_key(&k,6,1,bytes)==1&&bytes[0]==3);
 rd_keyboard_key(&k,224,0,bytes);assert(rd_keyboard_key(&k,42,1,bytes)==1&&bytes[0]==127);
 assert(rd_keyboard_key(&k,82,1,bytes)==3&&!memcmp(bytes,"\033[A",3));
 rd_keyboard_key(&k,226,1,bytes);assert(rd_keyboard_key(&k,4,1,bytes)==2&&bytes[0]==27&&bytes[1]=='a');
 assert(rd_keyboard_key(&k,4,0,bytes)==0);puts("TTY_KEYBOARD_MAPPING_PASS");return 0;}
