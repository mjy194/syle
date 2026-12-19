#include "nested_vmx.h"
#include <stddef.h>
struct field {uint16_t encoding;uint8_t width;bool ro;};
#define F(e,w) {e,w,false}
#define R(e,w) {e,w,true}
/* The M2 runtime presents this table as its virtual VMCS component set.
 * Standalone model fixtures distinguish omitted fields from invalid encodings. */
static const struct field fields[]={
#ifdef SYLE_NESTED_VMX
 /* VMCS12 guest addresses only. The adapter never installs these in VMCS01. */
 F(0x2006,64),F(0x2008,64),F(0x200a,64),F(0x2010,64),
#endif
#ifdef SYLE_NESTED_VMX_TIMER
 F(0x482e,32),
#endif
 F(0x800,16),F(0x802,16),F(0x804,16),F(0x806,16),F(0x808,16),F(0x80a,16),F(0x80c,16),F(0x80e,16),
 F(0xc00,16),F(0xc02,16),F(0xc04,16),F(0xc06,16),F(0xc08,16),F(0xc0a,16),F(0xc0c,16),
 F(0x201a,64),R(0x2400,64),F(0x2800,64),F(0x2802,64),F(0x2804,64),F(0x2806,64),F(0x2c00,64),F(0x2c02,64),
 F(0x4000,32),F(0x4002,32),F(0x4004,32),F(0x4006,32),F(0x4008,32),F(0x400a,32),
 F(0x400c,32),F(0x400e,32),F(0x4010,32),F(0x4012,32),F(0x4014,32),
 F(0x4016,32),F(0x4018,32),F(0x401a,32),F(0x401e,32),
 R(0x4400,32),R(0x4402,32),R(0x4404,32),R(0x4406,32),R(0x4408,32),R(0x440a,32),R(0x440c,32),R(0x440e,32),
 F(0x4800,32),F(0x4802,32),F(0x4804,32),F(0x4806,32),F(0x4808,32),F(0x480a,32),F(0x480c,32),F(0x480e,32),F(0x4810,32),F(0x4812,32),
 F(0x4814,32),F(0x4816,32),F(0x4818,32),F(0x481a,32),F(0x481c,32),F(0x481e,32),F(0x4820,32),F(0x4822,32),F(0x4824,32),F(0x4826,32),F(0x482a,32),F(0x4c00,32),
 F(0x6000,0),F(0x6002,0),F(0x6004,0),F(0x6006,0),
 R(0x6400,0),R(0x640a,0),
 F(0x6800,0),F(0x6802,0),F(0x6804,0),F(0x6806,0),F(0x6808,0),F(0x680a,0),F(0x680c,0),F(0x680e,0),F(0x6810,0),F(0x6812,0),F(0x6814,0),F(0x6816,0),F(0x6818,0),F(0x681a,0),F(0x681c,0),F(0x681e,0),F(0x6820,0),F(0x6822,0),F(0x6824,0),F(0x6826,0),
 F(0x6c00,0),F(0x6c02,0),F(0x6c04,0),F(0x6c06,0),F(0x6c08,0),F(0x6c0a,0),F(0x6c0c,0),F(0x6c0e,0),F(0x6c10,0),F(0x6c12,0),F(0x6c14,0),F(0x6c16,0)
 ,F(0x2808,64),F(0x2c04,64),F(0,16) /* append to preserve saved VMCS slots */
};
#define COUNT (sizeof(fields)/sizeof(fields[0]))
static_assert(COUNT<=NVMX_FIELDS,"VMCS12 storage");
static int find(uint64_t field,bool *high) {
    /* Keep the existing saved-image slot numbers. Optional fields precede
     * the main table, whose VMCS encodings are in increasing order. */
    uint64_t encoding=field&~UINT64_C(1);
    unsigned i=0;
    while(fields[i].encoding!=0x800&&fields[i].encoding!=encoding)i++;
    if(fields[i].encoding==0x800){
        unsigned end=COUNT;
        end-=3;
        if(field==0){*high=false;return COUNT-1;}
        if(encoding==0)return -1;
        if(encoding==0x2808||encoding==0x2c04){
            *high=(field&1)!=0;
            return (int)(end+(encoding==0x2c04));
        }
        while(i<end){
            unsigned mid=i+(end-i)/2;
            if(fields[mid].encoding<encoding)i=mid+1;
            else end=mid;
        }
    }
    if(i<COUNT&&fields[i].encoding==encoding&&(!(field&1)||fields[i].width==64)){
        *high=(field&1)!=0;
        return (int)i;
    }
    return -1;
}
static bool address(uint64_t p,unsigned bits) {
    return !(p&4095)&&!(p>>bits);
}
static struct nvmx_result result(struct nvmx *s,enum nvmx_status status,uint32_t error,uint64_t flags,uint64_t value) {
    if(status==NVMX_FAIL_VALID&&s->current==NVMX_NONE) status=NVMX_FAIL_INVALID;
    if(status==NVMX_SUCCESS||status==NVMX_FAIL_VALID||status==NVMX_FAIL_INVALID) {
        flags&=~UINT64_C(0x8d5); /* OF SF ZF AF PF CF */
        if(status==NVMX_FAIL_INVALID) flags|=1;
        if(status==NVMX_FAIL_VALID) {
            bool high=false;int i=find(0x4400,&high);
            s->fields[i]=error;flags|=1u<<6;
        }
    }
    return (struct nvmx_result){status,error,flags,value};
}
bool nvmx_init(struct nvmx *s,uint64_t on,uint64_t vmcs,unsigned bits) {
    if(!s||bits<32||bits>52||on==vmcs||!address(on,bits)||!address(vmcs,bits)) return false;
    *s=nvmx{};
    s->on_region=on;s->vmcs_region=vmcs;s->current=NVMX_NONE;s->physical_bits=bits;
    return true;
}
bool nvmx_bind_cleared(struct nvmx *s,uint64_t region,const uint64_t *saved) {
    if(!s||!s->root||s->active||s->running||s->prepared||s->current!=NVMX_NONE||
       region==s->on_region||!address(region,s->physical_bits)) return false;
    for(unsigned i=0;i<COUNT;i++) {
        uint64_t value=saved?saved[i]:0;
        if(fields[i].width==16)value=(uint16_t)value;
        if(fields[i].width==32)value=(uint32_t)value;
        s->fields[i]=value;
    }
    s->vmcs_region=region;
    s->launched=false;s->poisoned=false;s->initialized=saved!=NULL;
    return true;
}
struct nvmx_result nvmx_execute(struct nvmx *s,struct nvmx_request r) {
#define RET(st,err,val) return result(s,st,err,r.flags,val)
    if(s->prepared||s->running) {RET(NVMX_UNSUPPORTED,0,0);}
    if((unsigned)r.op>NVMX_RESUME) {RET(NVMX_UNSUPPORTED,0,0);}
    if(r.op==NVMX_ON) {
        if(s->root) {RET(NVMX_FAIL_VALID,15,0);}
        if(!address(r.operand,s->physical_bits)||r.region_revision!=NVMX_REVISION) {RET(NVMX_FAIL_INVALID,0,0);}
        if(r.operand!=s->on_region) {RET(NVMX_UNSUPPORTED,0,0);}
        s->root=true;s->current=NVMX_NONE;RET(NVMX_SUCCESS,0,0);
    }
    if(!s->root) {RET(NVMX_FAULT_UD,0,0);}
    if(r.op==NVMX_OFF) {
        if(s->active) s->poisoned=true;
        s->root=false;s->current=NVMX_NONE;RET(NVMX_SUCCESS,0,0);
    }
    if(r.op==NVMX_PTRST) {RET(NVMX_SUCCESS,0,s->current);}
    if(r.op==NVMX_PTRLD||r.op==NVMX_CLEAR) {
        bool clear=r.op==NVMX_CLEAR;
        if(!address(r.operand,s->physical_bits)) {RET(NVMX_FAIL_VALID,clear?2:9,0);}
        if(r.operand==s->on_region) {RET(NVMX_FAIL_VALID,clear?3:10,0);}
        if(r.operand!=s->vmcs_region) {RET(NVMX_UNSUPPORTED,0,0);}
        if(!clear&&r.region_revision!=NVMX_REVISION) {RET(NVMX_FAIL_VALID,11,0);}
        if(clear) {
            s->launched=false;s->initialized=true;s->active=false;s->poisoned=false;
            if(s->current==r.operand)s->current=NVMX_NONE;
        } else {
            if(!s->initialized||s->poisoned) {RET(NVMX_UNSUPPORTED,0,0);}
            s->current=r.operand;s->active=true;
        }
        RET(NVMX_SUCCESS,0,0);
    }
    if(s->current==NVMX_NONE) {RET(NVMX_FAIL_INVALID,0,0);}
    if(r.op==NVMX_LAUNCH||r.op==NVMX_RESUME) {
        if(r.op==NVMX_LAUNCH&&s->launched) {RET(NVMX_FAIL_VALID,4,0);}
        if(r.op==NVMX_RESUME&&!s->launched) {RET(NVMX_FAIL_VALID,5,0);}
        s->prepared=true;RET(NVMX_ENTRY_REQUEST,0,0);
    }
    bool high=false;int i=find(r.field,&high);
    /* Encodings with reserved bits cannot name an architectural component. */
    if((r.field&~UINT64_C(0x6fff))||
       ((r.field&1)&&((r.field>>13)&3)!=1)) {RET(NVMX_FAIL_VALID,12,0);}
    if(i<0) {
#ifdef SYLE_NESTED_VMX
        /* M2 exposes only its VMCS12 field table to L1. Reading or writing
         * an absent component fails the instruction in the current VMCS. */
        RET(NVMX_FAIL_VALID,12,0);
#else
        RET(NVMX_UNSUPPORTED,0,0);
#endif
    }
    if(r.op==NVMX_WRITE) {
        if(fields[i].ro) {RET(NVMX_FAIL_VALID,13,0);}
        if(high) s->fields[i]=(s->fields[i]&UINT32_MAX)|((uint64_t)(uint32_t)r.value<<32);
        else if(fields[i].width==16) s->fields[i]=(uint16_t)r.value;
        else if(fields[i].width==32) s->fields[i]=(uint32_t)r.value;
        else s->fields[i]=r.value;
        RET(NVMX_SUCCESS,0,0);
    }
    RET(NVMX_SUCCESS,0,high?s->fields[i]>>32:s->fields[i]);
#undef RET
}
bool nvmx_entry_commit(struct nvmx *s) {
    if(!s->prepared||!s->root||s->current==NVMX_NONE||s->running) return false;
    s->prepared=false;s->running=true;s->launched=true;return true;
}
bool nvmx_entry_cancel(struct nvmx *s) {
    if(!s->prepared||s->running) return false;
    s->prepared=false;return true;
}
struct nvmx_result nvmx_entry_fail(struct nvmx *s,uint32_t error,uint64_t flags) {
    if(!s->prepared||s->running||(error!=7&&error!=8)) return result(s,NVMX_UNSUPPORTED,0,flags,0);
    s->prepared=false;return result(s,NVMX_FAIL_VALID,error,flags,0);
}
bool nvmx_return_from_l2(struct nvmx *s) {
    if(!s||!s->running) return false;
    /* SDM 28.2: only a NORMAL virtual VM-exit clears entry-valid, preserving
     * all other bits. Internal L0 exits and failed entries do not call here. */
    bool high=false;int i=find(0x4016,&high);
    s->fields[i]&=~UINT64_C(0x80000000);
    s->running=false;return true;
}

bool nvmx_peek(const struct nvmx *s,uint64_t field,uint64_t *value) {
    bool high=false;int i=find(field,&high);
    if(!s||!value||i<0) return false;
    *value=high?s->fields[i]>>32:s->fields[i];return true;
}

bool nvmx_exit_store(struct nvmx *s,uint64_t field,uint64_t value) {
    bool high=false;int i=find(field,&high);
    if(!s||!s->running||i<0||high||(!fields[i].ro&&((field>>10)&3)!=2)) return false;
    if(fields[i].width==16)value=(uint16_t)value;
    if(fields[i].width==32)value=(uint32_t)value;
    s->fields[i]=value;return true;
}

struct nvmx_result nvmx_invept_result(struct nvmx *s,bool valid,uint64_t flags) {
    if(!s->root) return result(s,NVMX_FAULT_UD,0,flags,0);
    if(s->prepared||s->running) return result(s,NVMX_UNSUPPORTED,0,flags,0);
    return result(s,valid?NVMX_SUCCESS:NVMX_FAIL_VALID,valid?0:28,flags,0);
}

bool nvmx_exit_snapshot(struct nvmx *s,const uint64_t *field,const uint64_t *value,unsigned count) {
    if(!s||!field||!value||count>NVMX_FIELDS)return false;
    struct nvmx next=*s;
    for(unsigned i=0;i<count;i++)if(!nvmx_exit_store(&next,field[i],value[i]))return false;
    *s=next;return true;
}

/* SDM 27.8: no guest save, no successful launch transition, only these
 * exit-info fields change for this exact invalid-guest-state case. */
bool nvmx_failed_entry_finish(struct nvmx *s,uint64_t reason,uint64_t qualification) {
    if(!s||!s->prepared||s->running||!s->root||s->current==NVMX_NONE||
       reason!=UINT64_C(0x80000021)||qualification)return false;
    bool high=false;int r=find(0x4402,&high),q=find(0x6400,&high);
    s->fields[r]=reason;s->fields[q]=qualification;s->prepared=false;return true;
}

bool nvmx_failed_entry_reflect(struct nvmx *s,uint64_t reason,uint64_t qualification) {
    if(!s||!s->prepared||s->running||!s->root||s->current==NVMX_NONE||
       (reason&UINT64_C(0x80000000))==0u)return false;
    bool high=false;int r=find(0x4402,&high),q=find(0x6400,&high);
    if(r<0||q<0)return false;
    s->fields[r]=(uint32_t)reason;s->fields[q]=qualification;s->prepared=false;return true;
}

// Virtual VMX instruction model.

enum nested_local_invept_status nested_local_invept_check(
    uint64_t type,uint64_t eptp,uint64_t high,unsigned maxphys)
{
    /* Type is a full 64-bit register operand. Type 2 is not advertised. */
    if(maxphys<12 || maxphys>48)
        return NESTED_LOCAL_INVEPT_UNSUPPORTED; /* invalid monitor configuration */
    if(type!=1)return NESTED_LOCAL_INVEPT_INVALID28;
    uint64_t address_mask=((UINT64_C(1)<<maxphys)-1)&~UINT64_C(0xfff);
    if(eptp&~(address_mask|UINT64_C(0x7f)))
        return NESTED_LOCAL_INVEPT_INVALID28;
    unsigned memory_type=(unsigned)(eptp&7);
    unsigned walk_minus_one=(unsigned)((eptp>>3)&7);
    if((memory_type!=0 && memory_type!=6) ||
       (walk_minus_one!=3 && walk_minus_one!=4))
        return NESTED_LOCAL_INVEPT_INVALID28;
    /* This virtual capability profile advertises only WB, four-level, AD0.
     * UC/five-level/AD1 can be valid on other CPUs but not this virtual CPU. */
    if(memory_type!=6 || walk_minus_one!=3 || (eptp&(1u<<6)))
        return NESTED_LOCAL_INVEPT_INVALID28;
    /* Unimplemented descriptor-high policy is not fabricated VMfail(28). */
    if(high)return NESTED_LOCAL_INVEPT_UNSUPPORTED;
    return NESTED_LOCAL_INVEPT_OK;
}

enum nested_local_invept_status nested_local_invept_check_allcontexts(
    uint64_t type,uint64_t eptp,uint64_t high,unsigned maxphys)
{
    if(maxphys<12||maxphys>48)return NESTED_LOCAL_INVEPT_UNSUPPORTED;
    if(type==1)return nested_local_invept_check(type,eptp,high,maxphys);
    if(type!=2)return NESTED_LOCAL_INVEPT_INVALID28;
    if(high)return NESTED_LOCAL_INVEPT_UNSUPPORTED;
    return NESTED_LOCAL_INVEPT_OK;
}

/* Intel SDM Vol.3C VMX instruction reference: VMREAD r/m64,r64 (MR),
 * VMWRITE r64,r/m64 (RM). In both, reg encodes the field and r/m the data.
 * Operand size is fixed 64 in 64-bit mode, independent of REX.W.
 * Reference: 326019-sdm-vol-3c.pdf, VMREAD/VMWRITE instruction entries. */
static bool canonical48(uint64_t address) {
    return address<=UINT64_C(0x00007fffffffffff) ||
           address>=UINT64_C(0xffff800000000000);
}
static bool add(uint64_t a,uint64_t b,uint64_t *result) {
    if(b>UINT64_MAX-a) return false;
    *result=a+b;
    return true;
}
static bool byte(const uint8_t *code,size_t available,size_t *position,uint8_t *value) {
    if(*position>=available || *position>=15) return false;
    *value=code[(*position)++];
    return true;
}
static bool displacement(const uint8_t *code,size_t available,size_t *position,
                          unsigned bytes,int64_t *value) {
    uint32_t raw=0;
    for(unsigned i=0;i<bytes;i++) {
        uint8_t b;
        if(!byte(code,available,position,&b)) return false;
        raw|=(uint32_t)b<<(8*i);
    }
    /* Explicit sign extension avoids implementation-defined unsigned->signed. */
    if(bytes==1) *value=raw<0x80?raw:(int64_t)raw-0x100;
    else *value=raw<UINT32_C(0x80000000)?raw:(int64_t)raw-INT64_C(0x100000000);
    return true;
}
bool nested_decode_operand(const uint8_t *code,size_t available,uint64_t rip,
                           const uint64_t gpr[16],uint32_t expected_reason,
                           struct nested_operand *out) {
    if(!code || !gpr || !out || !canonical48(rip)) return false;
    size_t p=0;
    uint8_t b,rex=0,prefix=0,opcode,modrm;
    if(!byte(code,available,&p,&b)) return false;
    if(b==0x66 || b==0xf3) {
        prefix=b;
        if(!byte(code,available,&p,&b)) return false;
    }
    if(b>=0x40 && b<=0x4f) {
        rex=b;
        if(!byte(code,available,&p,&b)) return false;
    }
    if(b!=0x0f || !byte(code,available,&p,&opcode)) return false;
    uint8_t third=0;
    bool invept=opcode==0x38;
    if(invept) {
        if(prefix!=0x66 || !byte(code,available,&p,&third) || (third!=0x80 && third!=0x81))
            return false;
    }
    if(!byte(code,available,&p,&modrm)) return false;
    struct nested_operand result{};
    result.regA=0xff;result.regB=0xff;
    unsigned reason=0,mod=modrm>>6,rm=modrm&7,group=(modrm>>3)&7;
    if(invept && mod!=3) {
        result.op=third==0x80?NVMX_INVEPT:NVMX_INVVPID;
        result.memory=true;
        result.regB=group|((rex&4)?8:0);
        reason=third==0x80?50:53;
    } else if(opcode==0x01 && !prefix) {
        if(modrm==0xc2) { result.op=NVMX_LAUNCH;reason=20; }
        else if(modrm==0xc3) { result.op=NVMX_RESUME;reason=24; }
        else if(modrm==0xc4) { result.op=NVMX_OFF;reason=26; }
        else return false;
    } else if((opcode==0x78 || opcode==0x79) && !prefix && mod==3) {
        result.op=opcode==0x78?NVMX_READ:NVMX_WRITE;
        reason=opcode==0x78?23:25;
        result.regA=rm|((rex&1)?8:0);
        result.regB=group|((rex&4)?8:0);
    } else if(opcode==0x78 && !prefix && mod!=3) {
        result.op=NVMX_READ;reason=23;
        result.memory=true;result.regB=group|((rex&4)?8:0);
    } else if(opcode==0xc7 && mod!=3) {
        if(group==6) {
            if(prefix==0xf3) {result.op=NVMX_ON;reason=27;}
            else if(prefix==0x66) {result.op=NVMX_CLEAR;reason=19;}
            else {result.op=NVMX_PTRLD;reason=21;}
        } else if(group==7 && !prefix) {result.op=NVMX_PTRST;reason=22;}
        else return false;
        result.memory=true;
    } else return false;
    if(reason!=expected_reason) return false;
    if(!result.memory) {
        uint64_t next;
        if(!add(rip,p,&next) || !canonical48(next)) return false;
        result.length=(uint8_t)p;
        *out=result;
        return true;
    }
    unsigned disp_bytes=mod==1?1:mod==2?4:0;
    bool rip_relative=false,no_base=false;
    uint64_t base=0,index=0;
    if(rm==4) {
        uint8_t sib;
        if(!byte(code,available,&p,&sib)) return false;
        unsigned index_code=(sib>>3)&7,base_code=sib&7,scale=sib>>6;
        /* Index=4 suppresses the index only without REX.X. */
        if(index_code!=4 || (rex&2)) {
            uint64_t raw=gpr[index_code|((rex&2)?8:0)];
            if(raw>(UINT64_MAX>>scale)) return false;
            index=raw<<scale;
        }
        /* Mod=00/base=5 is base-less, even if REX.B is set. */
        if(mod==0 && base_code==5) {
            no_base=true;disp_bytes=4;
        } else base=gpr[base_code|((rex&1)?8:0)];
    } else if(mod==0 && rm==5) {
        /* This remains RIP-relative even with REX.B. */
        rip_relative=true;disp_bytes=4;
    } else base=gpr[rm|((rex&1)?8:0)];

    int64_t disp=0;
    if(disp_bytes && !displacement(code,available,&p,disp_bytes,&disp)) return false;
    uint64_t next_rip;
    if(!add(rip,p,&next_rip) || !canonical48(next_rip)) return false;
    if(rip_relative) base=next_rip;
    uint64_t ea;
    if(!add(base,index,&ea)) return false;
    if(disp>=0) {
        if(!add(ea,(uint64_t)disp,&ea)) return false;
    } else {
        uint64_t magnitude=(uint64_t)(-disp); /* disp fits signed 32 bits */
        if(ea>=magnitude) ea-=magnitude;
        else {
            /* A base-less signed disp32 can legitimately form a negative
             * canonical address; do not mistake that sign extension for
             * overflow. Other subtraction underflow is unsupported. */
            if(!no_base) return false;
            uint64_t negative=magnitude-ea;
            ea=UINT64_MAX-(negative-1);
        }
    }
    uint64_t last;
    unsigned width=invept?16:8;
    if(!canonical48(ea) || !add(ea,width-1,&last) || !canonical48(last) ||
       (result.op!=NVMX_INVVPID && (ea&0xfff)>4096-width)) return false;
    result.ea=ea;
    result.length=(uint8_t)p;
    *out=result;
    return true;
}

namespace {

    constexpr uint64_t kVmxCr4PceBit = UINT64_C(1) << 8;

    bool is_msr_supported(uint32_t msr) noexcept {
        return msr == 0x1d9u || msr == 0x277u || (msr >= 0x480u && msr <= 0x492u);
    }

    bool read_capability_msr(uint32_t msr, const vmx_nested_caps_config &cfg, uint64_t &value) noexcept {
        constexpr uint32_t kPrimary = (1u << 2) | (1u << 3) | (1u << 7) | (1u << 9) | (1u << 10) | (1u << 11) |
                                      (1u << 15) | (1u << 16) | (1u << 19) | (1u << 20) | (1u << 23) | (1u << 24) |
                                      (1u << 29) | (1u << 31);
        uint32_t effective_msr = msr;
        if (cfg.extended_profile && effective_msr >= 0x48du && effective_msr <= 0x490u)
            effective_msr = 0x481u + (effective_msr - 0x48du);

        switch (effective_msr) {
            case 0x480u:
                value = NVMX_REVISION | (UINT64_C(4096) << 32) | (UINT64_C(6) << 50);
                if (cfg.extended_profile)
                    value |= UINT64_C(1) << 55;
                return true;
            case 0x481u:
                value = UINT64_C(9) << 32;
                if (cfg.vmx_timer_enabled)
                    value |= UINT64_C(1) << 38;
                return true;
            case 0x482u:
                value = static_cast<uint64_t>(kPrimary) << 32;
                return true;
            case 0x483u:
                value = UINT64_C(0x8204) << 32;
                if (cfg.extended_profile && cfg.pmu_available)
                    value |= UINT64_C(1) << 44;
                return true;
            case 0x484u:
                value = UINT64_C(0x204) << 32;
                if (cfg.extended_profile && cfg.pmu_available)
                    value |= UINT64_C(1) << 45;
                return true;
            case 0x491u:
            case 0x492u:
                value = 0;
                return true;
            case 0x485u:
                value = cfg.vmx_timer_enabled ? static_cast<uint64_t>(cfg.timer_shift) : 0u;
                return true;
            case 0x486u:
                value = 0x80000021u;
                return true;
            case 0x487u:
                value = 0xe005003fu;
                return true;
            case 0x488u:
                value = 0x2000u;
                return true;
            case 0x489u:
                value = 0x26f8u | kVmxCr4PceBit;
                if (cfg.extended_profile)
                    value |= cfg.extra_cr4;
                return true;
            case 0x48au:
                value = 0x2eu;
                return true;
            case 0x48bu:
                value = UINT64_C(2) << 32;
                if (cfg.extended_profile)
                    value |= UINT64_C(1) << 37;
                if (cfg.secondary_tsc_scaling)
                    value |= UINT64_C(1) << 39;
                return true;
            case 0x48cu:
                value = (1u << 6) | (1u << 14) | (1u << 20) | (1u << 25) | (1u << 26);
                if (cfg.extended_profile)
                    value |= (1u << 16) | (1u << 17) | (UINT64_C(0xf01) << 32);
                return true;
            default:
                return false;
        }
    }

}  // namespace

extern "C" {

bool vmx_nested_msr_supported(uint32_t msr) {
    return is_msr_supported(msr);
}

bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value) {
    return cfg && value && read_capability_msr(msr, *cfg, *value);
}

}  // extern "C"
