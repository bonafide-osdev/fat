//              ---- names.c ----
// this source code (making up part of the FAT driver)
// is copyright 2008 John Hawthorn and ScottNZ LTD, ALL RIGHTS RESERVED
// this code is covered by the BGL (BFOS Global License)

// What files are called. FAT's own names are all capitals, and at most 8 characters with 3 after
// the dot. Others have a long name as well, which is in UTF-16

#include "ctype.h"
#include "stdio.h"
#include "string.h"

#include "fat.h"

#define BASE 8
#define EXT 3

void fat_short_name(const fat_dir *entry, char name[13]){
	size_t length = 0;
	for(size_t i = 0; i < sizeof(entry->DIR_name); i++){
		u8 c = entry->DIR_name[i];
		if(c == ' '){
			continue;
		}
		if(i == 0 && c == 0x05){
			c = NAME_DELETED; // (it's that letter, but it hasn't been deleted)
		}
		if(i >= BASE && memchr(name, '.', length) == NULL){
			name[length++] = '.';
		}
		if(entry->NTreserved & ((i < BASE) ? SMALL_BASE : SMALL_EXT)){
			c = (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
		}
		name[length++] = c;
	}
	name[length] = '\0';
}

static u8 capital(char c){
	return (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
}

bool fat_same_name(const char *a, const char *b, size_t length){
	for(size_t i = 0; i < length; i++){
		if(a[i] == '\0' || capital(a[i]) != capital(b[i])){
			return false;
		}
	}
	return a[length] == '\0';
}

u8 fat_checksum(const u8 name[11]){
	u8 sum = 0;
	for(size_t i = 0; i < 11; i++){
		sum = ((sum & 1) << 7) + (sum >> 1) + name[i];
	}
	return sum;
}

void fat_from_utf16(const u16 *from, size_t length, char to[NAME_SPACE]){
	for(size_t i = 0; i < length; i++){
		u32 c = from[i];
		if(c >= 0xD800 && c < 0xDC00 && i + 1 < length && from[i + 1] >= 0xDC00 && from[i + 1] < 0xE000){
			c = 0x10000 + ((c - 0xD800) << 10) + (from[++i] - 0xDC00); // (it's in two)
			*to++ = 0xF0 | (c >> 18);
			*to++ = 0x80 | ((c >> 12) & 0x3F);
			*to++ = 0x80 | ((c >> 6) & 0x3F);
			*to++ = 0x80 | (c & 0x3F);
			continue;
		}
		if(c >= 0xD800 && c < 0xE000){
			c = 0xFFFD; // (half of one)
		}
		if(c < 0x80){
			*to++ = c;
		}else if(c < 0x800){
			*to++ = 0xC0 | (c >> 6);
			*to++ = 0x80 | (c & 0x3F);
		}else{
			*to++ = 0xE0 | (c >> 12);
			*to++ = 0x80 | ((c >> 6) & 0x3F);
			*to++ = 0x80 | (c & 0x3F);
		}
	}
	*to = '\0';
}

int fat_to_utf16(const char *from, u16 to[NAME_MAX_16]){
	const u8 *at = (const u8 *)from;
	int length = 0;
	const size_t size = strlen(from);
	// (Windows can't open those that end like this. "." and ".." are taken too)
	if(size == 0 || from[size - 1] == '.' || from[size - 1] == ' '){
		return -1;
	}
	while(*at != 0){
		u32 c = *at++;
		if(c < ' ' || c == 127 || strchr("\"*/:<>?\\|", c) != NULL){
			return -1;
		}
		if(c >= 0x80){
			const int more = (c >= 0xC2 && c < 0xE0) ? 1 : (c >= 0xE0 && c < 0xF0) ? 2 : (c >= 0xF0 && c < 0xF5) ? 3 : 0;
			if(more == 0){
				return -1;
			}
			c &= 0x3F >> more;
			for(int i = 0; i < more; i++){
				if((*at & 0xC0) != 0x80){
					return -1;
				}
				c = (c << 6) | (*at++ & 0x3F);
			}
			if(c < ((more == 1) ? 0x80u : (more == 2) ? 0x800u : 0x10000u) || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)){
				return -1;
			}
		}
		if(length + (c >= 0x10000) >= NAME_MAX_16){
			return -1;
		}
		if(c >= 0x10000){
			to[length++] = 0xD800 + ((c - 0x10000) >> 10);
			c = 0xDC00 + (c & 0x3FF);
		}
		to[length++] = c;
	}
	return length;
}

bool fat_make_short(const char *name, fat_dir *entry, bool *number){
	const char *dot = strrchr(name, '.');
	size_t skip = 0;
	bool small[2] = { false, false }, big[2] = { false, false };
	*number = false;
	while(name[skip] == '.' || name[skip] == ' '){
		skip++;
		*number = true;
	}
	if(dot < name + skip){
		dot = NULL; // (it's at the start)
	}
	memset(entry->DIR_name, ' ', sizeof(entry->DIR_name));
	size_t used[2] = { 0, 0 };
	for(const char *from = name + skip; *from != '\0'; from++){
		const u8 c = *from;
		const int part = (dot != NULL && from > dot) ? 1 : 0;
		if(from == dot){
			continue; // (it isn't in there)
		}
		if(c == ' ' || c == '.'){
			*number = true;
			continue;
		}
		if((c & 0xC0) == 0x80){
			continue; // (the rest of a letter that isn't ASCII)
		}
		if(used[part] == ((part == 0) ? BASE : EXT)){
			*number = true;
			continue;
		}
		const bool ok = (c < 0x80 && strchr("+,;=[]", c) == NULL);
		*number = *number || !ok;
		small[part] = small[part] || (c >= 'a' && c <= 'z');
		big[part] = big[part] || (c >= 'A' && c <= 'Z');
		entry->DIR_name[part * BASE + used[part]++] = ok ? capital(c) : '_';
	}
	if(used[0] == 0){
		entry->DIR_name[0] = '_';
		*number = true;
	}
	if(*number || (small[0] && big[0]) || (small[1] && big[1])){
		entry->NTreserved = 0;
		return false;
	}
	entry->NTreserved = (small[0] ? SMALL_BASE : 0) | (small[1] ? SMALL_EXT : 0);
	return true;
}

// How much of a name there's room for, before its number
static size_t base_length(const u8 name[11], size_t digits){
	size_t length = 0;
	while(length < BASE - 1 - digits && name[length] != ' '){
		length++;
	}
	return length;
}

void fat_number_name(u8 name[11], u32 number){
	char digits[12];
	const size_t count = snprintf(digits, sizeof(digits), "%u", (unsigned)number);
	const size_t at = base_length(name, count);
	memset(name + at, ' ', BASE - at);
	name[at] = '~';
	memcpy(name + at + 1, digits, count);
}

u32 fat_name_number(const u8 base[11], const u8 name[11]){
	const u8 *mark = memchr(name, '~', BASE);
	if(mark == NULL || memcmp(base + BASE, name + BASE, EXT) != 0){
		return 0;
	}
	u32 number = 0;
	size_t digits = 0;
	for(const u8 *c = mark + 1; c < name + BASE && *c >= '0' && *c <= '9'; c++){
		number = number * 10 + (*c - '0');
		digits++;
	}
	const size_t length = mark - name;
	if(digits == 0 || digits > BASE - 2 || length != base_length(base, digits) || memcmp(base, name, length) != 0){
		return 0;
	}
	return number;
}
