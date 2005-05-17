#include "os.h"
#include "io.h"
#include "stdio.h"
#include "debug.h"

static void sendbytetolpt(unsigned char b){
   outportb(0x378, b); // data register (+0)

   unsigned char tmp = inportb(0x378 + 2); // control register (+2)
   outportb(0x378 + 2, tmp | 1); // Set Low pulse >0.5 us to send
   
   for (unsigned int i = 0; i < 0xFF; i++) // should delay 0.5us (won't work on faster processors, i think)
      __asm__ volatile("nop"::);

   outportb(0x378 + 2, tmp);
} 

void dump_lpt(char *location, size_t length){
	grab_ioports(0x378, 1);
	grab_ioports(0x378 + 2, 1);
	
	printf("dumping");
	for(size_t i=0; i < length; i++){
		printf(".");
		sendbytetolpt((unsigned char)location[i]);
	}
}
