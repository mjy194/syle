#ifndef SYLE_VMX_IO_INSTRUCTION_H
#define SYLE_VMX_IO_INSTRUCTION_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Match a scalar IN/OUT instruction against VMX I/O exit qualification.
 * Supports byte/dword or 66-prefixed word forms in 32/64-bit operand-default
 * code. Caller proves mode, privilege, DX port (for non-immediate forms),
 * instruction fetch and safe retirement. String/REP/address/REX prefixes
 * are outside this decoder's contract. No device or VMCS side effects. */
static inline bool vmx_scalar_io_encoding(uint64_t q,unsigned len,const uint8_t*b,unsigned n){
 if(!b||!len||len>3||n<len||(q&~UINT64_C(0xffff004b)))return false;
 unsigned size=q&7;if(size!=0&&size!=1&&size!=3)return false;
 bool word=size==1,input=!!(q&8),imm=!!(q&64);
 unsigned at=0;if(word){if(b[at++]!=0x66)return false;}
 unsigned opcode=(imm?0xe4:0xec)+(input?0:2)+(size==0?0:1);
 if(at>=len||b[at++]!=opcode)return false;
 if(imm){if(((q>>16)&0xffff)>255||at>=len||b[at++]!=(uint8_t)(q>>16))return false;}
 return at==len;
}
#ifdef __cplusplus
}
#endif
#endif
