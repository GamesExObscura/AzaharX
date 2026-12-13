// SPDX-License-Identifier: MIT
// Private DoubleShot GamePad Edition, 2026-12-10. Shared PC/firmware contract.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define DS_COUNTRY_REQUEST 11u
#define DS_COUNTRY_RESPONSE 0x19u
#define DS_COUNTRY_CAPABILITY 256u
#define DS_COUNTRY_BYTES 8u
typedef struct { char code[3]; const char* name; } ds_country_t;
// ISO codes supported by the pinned ESP-IDF 5.5 country-code API.
// World-safe "01" is deliberately not offered as a substitute for a country.
static const ds_country_t ds_countries[] = {
 {"US","United States"},{"CA","Canada"},{"GB","United Kingdom"},{"IE","Ireland"},
 {"AU","Australia"},{"AT","Austria"},{"BE","Belgium"},{"BG","Bulgaria"},
 {"BR","Brazil"},{"CN","China"},{"HR","Croatia"},{"CY","Cyprus"},
 {"CZ","Czechia"},{"DK","Denmark"},{"EE","Estonia"},{"FI","Finland"},
 {"FR","France"},{"DE","Germany"},{"GR","Greece"},{"HK","Hong Kong"},
 {"HU","Hungary"},{"IS","Iceland"},{"IN","India"},{"IT","Italy"},
 {"JP","Japan"},{"KR","South Korea"},{"LV","Latvia"},{"LI","Liechtenstein"},
 {"LT","Lithuania"},{"LU","Luxembourg"},{"MT","Malta"},{"MX","Mexico"},
 {"NL","Netherlands"},{"NZ","New Zealand"},{"NO","Norway"},{"PL","Poland"},
 {"PT","Portugal"},{"RO","Romania"},{"SK","Slovakia"},{"SI","Slovenia"},
 {"ES","Spain"},{"SE","Sweden"},{"CH","Switzerland"},{"TW","Taiwan"}
};
#define DS_COUNTRY_COUNT (sizeof(ds_countries)/sizeof(ds_countries[0]))
static inline unsigned ds_country_pack(const char* code) {
 return (unsigned)(uint8_t)code[0] | ((unsigned)(uint8_t)code[1]<<8);
}
static inline int ds_country_index(unsigned code) {
 for(unsigned i=0;i<DS_COUNTRY_COUNT;++i)if(ds_country_pack(ds_countries[i].code)==code)return (int)i;
 return -1;
}
static inline int ds_country_valid_request(const uint8_t* p,size_t n) {
 return n==DS_COUNTRY_BYTES && p[0]==1 && p[1]<=1 &&
  p[4]=='D' && p[5]=='S' && p[6]=='R' && p[7]=='G' &&
  (p[1]==0 ? p[2]==0 && p[3]==0 : ds_country_index(ds_country_pack((const char*)p+2))>=0);
}
