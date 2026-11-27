#ifndef RD_TTY_KEYBOARD_H
#define RD_TTY_KEYBOARD_H
/* USB HID keyboard usages -> terminal bytes. The boot console currently uses
 * the US ASCII layout; layout/IME policy belongs in the later console service. */
struct rd_keyboard {unsigned modifiers;int caps;};
static unsigned rd_keyboard_key(struct rd_keyboard *k,unsigned usage,int down,char out[8])
{
 if(usage>=224&&usage<=231){unsigned bit=1U<<(usage-224);if(down)k->modifiers|=bit;else k->modifiers&=~bit;return 0;}
 if(!down)return 0;if(usage==57){k->caps=!k->caps;return 0;}
 int shift=!!(k->modifiers&0x22),control=!!(k->modifiers&0x11),alt=!!(k->modifiers&0x44);char c=0;
 if(usage>=4&&usage<=29){c=(char)('a'+usage-4);if(control)c=(char)(usage-3);else if(shift!=k->caps)c-=32;}
 else if(usage>=30&&usage<=39){const char *map=shift?"!@#$%^&*()":"1234567890";c=map[usage-30];}
 else {switch(usage){case 40:c='\r';break;case 41:c=27;break;case 42:c=127;break;case 43:c='\t';break;case 44:c=' ';break;
  case 45:c=shift?'_':'-';break;case 46:c=shift?'+':'=';break;case 47:c=shift?'{':'[';break;case 48:c=shift?'}':']';break;
  case 49:c=shift?'|':'\\';break;case 51:c=shift?':':';';break;case 52:c=shift?'"':'\'';break;case 53:c=shift?'~':'`';break;
  case 54:c=shift?'<':',';break;case 55:c=shift?'>':'.';break;case 56:c=shift?'?':'/';break;default:break;}}
 if(c){if(control&&c>=64&&c<=95)c&=31;if(alt){out[0]=27;out[1]=c;return 2;}out[0]=c;return 1;}
 const char *sequence=usage==79?"\033[C":usage==80?"\033[D":usage==81?"\033[B":usage==82?"\033[A":usage==74?"\033[H":usage==77?"\033[F":usage==76?"\033[3~":usage==75?"\033[5~":usage==78?"\033[6~":0;
 unsigned n=0;if(sequence)while(sequence[n]){out[n]=sequence[n];n++;}return n;
}
#endif
