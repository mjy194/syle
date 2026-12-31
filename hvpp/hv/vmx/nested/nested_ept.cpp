#include "nested_ept.h"
#include <stddef.h>

static bool permissions_valid(uint8_t p) {
    return !(p&~7u) && (!(p&2) || (p&1)) && (!(p&4) || (p&1));
}
static bool host_page_valid(uint64_t hpa,uint64_t limit) {
    return hpa<limit && !(hpa&0xfff);
}
static struct nested_ept_result walk_core(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy,bool ad,struct nested_ept_ad_trace *trace,bool prefix,bool ignore_ad0,bool memory,bool classified) {
    struct nested_ept_result r{};
    r.status=classified?NESTED_EPT_UNSUPPORTED:NESTED_EPT_MALFORMED_UNSUPPORTED;
    struct nested_ept_ad_trace staged{};
    if(!policy||policy->maxphys<12||policy->maxphys>48) return r;
    uint64_t limit=UINT64_C(1)<<policy->maxphys;
    staged.maxphys=policy->maxphys;
    uint64_t address_mask=(limit-1)&~UINT64_C(4095);
    /* Memory type WB (6), walk length 4 (encoded 3), explicit A/D mode. */
    if(!resolve || l2_gpa>=limit ||
       (access!=1 && access!=2 && access!=4) ||
       (memory ? ((eptp12&~address_mask)!=0x18 && (eptp12&~address_mask)!=0x1e)
               : (eptp12&~address_mask)!=(ad?0x5e:0x1e))) return r;
    uint64_t table_gpa=eptp12&address_mask;
    r.effective12=7;
    for(unsigned level=4;level;--level) {
        uint64_t table_hpa=0;
        const uint64_t *table=NULL;
        uint8_t table_perm=0;
        if(!resolve(context,table_gpa,1,&table_hpa,&table,&table_perm) ||
           !host_page_valid(table_hpa,limit) || !table ||
           ((uintptr_t)table&0xfff) || !permissions_valid(table_perm) ||
           !(table_perm&1)) {
            r.status=NESTED_EPT_L0_BACKING_DENIED;
            return r;
        }
        unsigned shift=12+9*(level-1);
        uint64_t entry=table[(l2_gpa>>shift)&0x1ff];
#ifdef SYLE_NESTED_VMX
        /* L1 Linux uses architectural software-available EPT bits. Exclude
         * these from the entry decoded by L0, never from the actual table. */
        if(memory && ignore_ad0)
            entry&=~((UINT64_C(0x7f)<<52)|(UINT64_C(1)<<11)|(UINT64_C(1)<<63));
#endif
        uint8_t perm=(uint8_t)(entry&7);
        r.effective12 &= perm;
        /* Nonpresent ignores all remaining fields, including PS/reserved. */
        if(!perm) {
            if(ad&&prefix) *trace=staged;
            r.status=NESTED_EPT_L1_DENIED;
            return r;
        }
        if(classified) {
            /* Intel SDM Vol3C 326019-084US §29.3.3.1: present
             * W=1/R=0 and reserved physical-address bits are misconfig.
             * Do not conflate unknown/unsupported feature fields with this. */
            uint64_t physical_reserved=UINT64_C(0x000ffffffffff000)&~address_mask;
            if(((perm&2)&&!(perm&1)) || (entry&physical_reserved)) {
                r.status=NESTED_EPT_MISCONFIG;return r;
            }
            /* Table29-7: PT bit7 is ignored (not a large-page flag). */
            if(level==1)entry&=~UINT64_C(0x80);
            bool known_leaf=level==1 || ((level==2||level==3)&&(entry&0x80));
            if(!known_leaf && (entry&UINT64_C(0xf8))) {
                /* Tables29-2/4/6: nonleaf bits7:3 reserved zero;
                 * at PDPTE/PDE bit7=1 instead selects a leaf above. */
                r.status=NESTED_EPT_MISCONFIG;return r;
            }
            if(known_leaf) {
                unsigned mt=(entry>>3)&7;
                uint64_t alignment=(UINT64_C(1)<<shift)-1;
                if(mt==2 || mt==3 || mt==7 || ((entry&address_mask)&alignment)) {
                    r.status=NESTED_EPT_MISCONFIG;return r;
                }
            }
        }
        bool large=(entry&0x80)!=0;
        if(large && !((level==2 && policy->allow_2m) ||
                      (level==3 && policy->allow_1g))) return r;
        bool leaf=level==1||large;
        uint64_t allowed=address_mask|7;
        if(leaf) allowed|=memory?0x78:0x38; /* explicit mode additionally allows IPAT */
        if(large) allowed|=0x80;
        if(ad) allowed|=leaf?0x300:0x100;
        else if(ignore_ad0) allowed|=0x300;
        uint8_t mt=(entry>>3)&7;
        bool type_ok=memory?(mt==0||mt==1||mt==4||mt==5||mt==6):mt==6;
        if(!permissions_valid(perm) || (entry&~allowed) || (leaf&&!type_ok)) return r;
        if(ad) staged.entries[staged.count++]=(struct nested_ept_ad_entry){
            .entry_gpa=table_gpa+(((l2_gpa>>shift)&0x1ff)*8),
            .raw=entry,.table_hpa=table_hpa,.leaf=leaf};
        uint64_t base=entry&address_mask;
        if(!leaf) {
            table_gpa=base;
            continue;
        }
        /* 4K/PT, 2M/PD or 1G/PDPT: lower address bits must be reserved zero. */
        uint64_t offset_mask=(UINT64_C(1)<<shift)-1;
        if(base&offset_mask) return r;
        uint64_t l1_gpa=base+(l2_gpa&offset_mask);
        if(l1_gpa>=limit) return r;
        r.leaf_resolved=true;
        if(memory) {
            r.memory_explicit=true;r.leaf_type=mt;
            r.ignore_pat=(entry&0x40)!=0;r.walk_type=eptp12&7;
        }
        r.l1_gpa=l1_gpa;
        if(!(r.effective12&access)) {
            if(ad&&prefix) {staged.leaf_level=level;*trace=staged;}
            r.status=NESTED_EPT_L1_DENIED;
            return r;
        }
        uint64_t leaf_hpa=0;
        const uint64_t *unused=NULL;
        uint8_t leaf_perm=0;
        uint64_t page=l1_gpa&~UINT64_C(4095);
        if(!resolve(context,page,access,&leaf_hpa,&unused,&leaf_perm) ||
           !host_page_valid(leaf_hpa,limit) || !permissions_valid(leaf_perm)) {
            r.status=NESTED_EPT_L0_BACKING_DENIED;
            return r;
        }
        r.hpa=leaf_hpa+(l1_gpa&0xfff);
        r.effective02=r.effective12&leaf_perm;
        r.status=(r.effective02&access)?NESTED_EPT_OK:NESTED_EPT_L0_BACKING_DENIED;
        if(ad && r.status==NESTED_EPT_OK) {staged.leaf_level=level;*trace=staged;}
        return r;
    }
    return r;
}
struct nested_ept_result nested_ept_walk_policy(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy) {
    return walk_core(eptp12,l2_gpa,access,resolve,context,policy,false,NULL,false,false,false,false);
}
struct nested_ept_result nested_ept_ad_walk(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy,struct nested_ept_ad_trace *trace) {
    if(!trace) { struct nested_ept_result err{}; err.status=NESTED_EPT_MALFORMED_UNSUPPORTED; return err; }
    *trace=nested_ept_ad_trace{};
    return walk_core(eptp12,l2_gpa,access,resolve,context,policy,true,trace,false,false,false,false);
}
struct nested_ept_result nested_ept_ad_walk_prefix(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy,struct nested_ept_ad_trace *trace) {
    if(!trace) { struct nested_ept_result err{}; err.status=NESTED_EPT_MALFORMED_UNSUPPORTED; return err; }
    *trace=nested_ept_ad_trace{};
    return walk_core(eptp12,l2_gpa,access,resolve,context,policy,true,trace,true,false,false,false);
}
struct nested_ept_result nested_ept_walk_ad0_ignored(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy) {
    return walk_core(eptp12,l2_gpa,access,resolve,context,policy,false,NULL,false,true,false,false);
}
struct nested_ept_result nested_ept_walk(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context) {
    const struct nested_ept_policy strict={48,false,false};
    return nested_ept_walk_policy(eptp12,l2_gpa,access,resolve,context,&strict);
}

struct nested_ept_result nested_ept_walk_memory(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy) {
    return walk_core(eptp12,l2_gpa,access,resolve,context,policy,false,NULL,false,true,true,false);
}

struct nested_ept_result nested_ept_walk_classified(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy) {
    return walk_core(eptp12,l2_gpa,access,resolve,context,policy,false,NULL,false,true,false,true);
}

struct nested_ept_result nested_ept_walk_memory_classified(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy) {
    return walk_core(eptp12,l2_gpa,access,resolve,context,policy,false,NULL,false,true,true,true);
}

// EPT02 walk and bounded table composition.

static bool perms(uint8_t p) {
    return !(p&~7u)&&(!(p&2)||(p&1))&&(!(p&4)||(p&1));
}
static bool update_core(const struct nested_ept_ad_trace *t,bool dirty,
    nested_ept_mutable_resolve_fn resolve,void *context,bool prefix) {
    if(!t||!resolve||t->maxphys<12||t->maxphys>48||t->count>4) return false;
    bool full=t->leaf_level!=0;
    if(full) {
        if(t->count<2||t->leaf_level!=5-t->count) return false;
    } else if(!prefix||t->count>3) return false;
    uint64_t limit=UINT64_C(1)<<t->maxphys,address_mask=(limit-1)&~UINT64_C(4095);
    uint64_t *targets[4],set_bits[4];
    for(unsigned i=0;i<t->count;i++) {
        const struct nested_ept_ad_entry *e=&t->entries[i];
        bool leaf=full&&i+1==t->count;
        uint8_t p12=e->raw&7;
        if(e->leaf!=leaf||!p12||!perms(p12)||(dirty&&!(p12&2))||
           e->entry_gpa>=limit||(e->entry_gpa&7)||
           e->table_hpa>=limit||(e->table_hpa&4095)) return false;
        uint64_t allowed=address_mask|7|0x100;
        uint64_t ad_mask=leaf?0x300:0x100;
        if(leaf) allowed|=0x238;
        if(leaf&&t->leaf_level>1) allowed|=0x80;
        if((e->raw&~allowed)||(leaf&&((e->raw>>3)&7)!=6)||
           (leaf&&((e->raw&0x80)!=0)!=(t->leaf_level>1))) return false;
        if(leaf) {
            unsigned shift=12+9*(t->leaf_level-1);
            if((e->raw&address_mask)&((UINT64_C(1)<<shift)-1)) return false;
        } else if(i+1<t->count && (e->raw&address_mask)!=(t->entries[i+1].entry_gpa&~UINT64_C(4095))) return false;
        uint64_t hpa=0,*page=NULL;uint8_t p01=0;
        if(!resolve(context,e->entry_gpa&~UINT64_C(4095),3,&hpa,&page,&p01)||
           !page||((uintptr_t)page&4095)||hpa!=e->table_hpa||
           !perms(p01)||(p01&3)!=3) return false;
        uint64_t *entry=&page[(e->entry_gpa&4095)/8];
        if((*entry&~ad_mask)!=(e->raw&~ad_mask)) return false;
        targets[i]=entry;
        /* Failed-walk prefix mode is strictly A-only: current D survives OR,
         * but even a previously observed D is not newly restored here. */
        set_bits[i]=prefix?0x100:0x100|(e->raw&ad_mask)|((leaf&&dirty)?0x200:0);
    }
    /* Every target passed ownership, permission and identity checks. OR,
     * rather than assign, also preserves any alias target's earlier OR. */
    for(unsigned i=0;i<t->count;i++) *targets[i]|=set_bits[i];
    return true;
}

bool nested_ept_ad_update(const struct nested_ept_ad_trace *trace,bool dirty,
    nested_ept_mutable_resolve_fn resolve,void *context) {
    return update_core(trace,dirty,resolve,context,false);
}
bool nested_ept_ad_update_prefix(const struct nested_ept_ad_trace *trace,
    nested_ept_mutable_resolve_fn resolve,void *context) {
    return update_core(trace,false,resolve,context,true);
}

struct nested_sparse_node {
    struct nested_sparse_page self,table;
    struct nested_sparse_node *next;
};
struct nested_sparse_leaf {
    struct nested_sparse_page self;
    uint64_t gpa;
    struct nested_ept_result resolved;
    struct nested_sparse_leaf *next;
    bool committed,tracked;
    uint8_t installedperm;
};
static_assert(sizeof(struct nested_sparse_node)<=4096,"node metadata page");
static_assert(sizeof(struct nested_sparse_leaf)<=4096,"leaf metadata page");
static bool address_ok(const struct nested_ept_sparse *t,uint64_t p) {
    return !(p&4095) && p<(UINT64_C(1)<<t->maxphys);
}
static bool perm_ok(uint8_t p) {
    return p && !(p&~7u) && (!(p&2)||(p&1)) && (!(p&4)||(p&1));
}
static void retain_page(struct nested_ept_sparse *t,struct nested_sparse_page page) {
    if(t->retained_count<2u) t->retained_pages[t->retained_count++]=page;
    t->poisoned=true;
}
static bool free_retained_pages(struct nested_ept_sparse *t) {
    uint8_t remain=0;
    for(uint8_t i=0;i<t->retained_count;i++) {
        if(!t->ops.free(t->context,t->retained_pages[i]))
            t->retained_pages[remain++]=t->retained_pages[i];
    }
    for(uint8_t i=remain;i<2u;i++) t->retained_pages[i]=nested_sparse_page{};
    t->retained_count=remain;
    return remain==0;
}
static bool alloc_page(struct nested_ept_sparse *t,struct nested_sparse_page *p) {
    if(!t->ops.alloc(t->context,p)) return false;
    if(!address_ok(t,p->hpa)||!p->view||((uintptr_t)p->view&4095)) {
        if(!t->ops.free(t->context,*p)) retain_page(t,*p);
        return false;
    }
    return true;
}
static void zero_table(struct nested_sparse_node *n) {
    uint64_t *p=static_cast<uint64_t *>(n->table.view);
    for(unsigned i=0;i<512;i++) p[i]=0;
}
static struct nested_sparse_node *new_node(struct nested_ept_sparse *t) {
    struct nested_sparse_page table,meta;
    if(!alloc_page(t,&table)) return NULL;
    if(!alloc_page(t,&meta)) {
        if(!t->ops.free(t->context,table)) retain_page(t,table);
        return NULL;
    }
    auto *n=static_cast<nested_sparse_node *>(meta.view);
    *n=nested_sparse_node{};n->self=meta;n->table=table;
    zero_table(n);
    return n;
}
static bool free_nodes(struct nested_ept_sparse *t,struct nested_sparse_node **list,
    struct nested_sparse_node *keep) {
    bool all_ok=true;
    struct nested_sparse_node **link=list;
    while(*link) {
        struct nested_sparse_node *n=*link;
        if(n==keep) {link=&n->next;continue;}
        if(n->table.hpa||n->table.view) {
            if(t->ops.free(t->context,n->table)) {
                n->table=nested_sparse_page{};
            } else {
                all_ok=false;
                link=&n->next;
                continue;
            }
        }
        struct nested_sparse_node *next=n->next;
        struct nested_sparse_page meta=n->self;
        if(t->ops.free(t->context,meta)) {
            *link=next;
        } else {
            all_ok=false;
            link=&n->next;
        }
    }
    return all_ok;
}
static void release_or_quarantine_staged(struct nested_ept_sparse *t,struct nested_sparse_node *staged) {
    if(!free_nodes(t,&staged,NULL)) {
        while(staged) {
            struct nested_sparse_node *next=staged->next;
            staged->next=t->nodes;t->nodes=staged;staged=next;
        }
        t->poisoned=true;
    }
}
static bool free_leaves(struct nested_ept_sparse *t) {
    bool all_ok=true;
    struct nested_sparse_leaf **link=&t->leaves;
    while(*link) {
        struct nested_sparse_leaf *p=*link;
        struct nested_sparse_leaf *next=p->next;
        struct nested_sparse_page self=p->self;
        if(t->ops.free(t->context,self)) {
            *link=next;
        } else {
            all_ok=false;
            link=&p->next;
        }
    }
    return all_ok;
}
static struct nested_sparse_node *find_node(struct nested_ept_sparse *t,uint64_t hpa) {
    for(struct nested_sparse_node *n=t->nodes;n;n=n->next)
        if(n->table.hpa==hpa) return n;
    return NULL;
}
bool nested_ept_sparse_init(struct nested_ept_sparse *t,
    const struct nested_sparse_ops *ops,void *context,unsigned maxphys) {
    return nested_ept_sparse_init_mode(t,ops,context,maxphys,false);
}
bool nested_ept_sparse_init_mode(struct nested_ept_sparse *t,
    const struct nested_sparse_ops *ops,void *context,unsigned maxphys,bool hardware_ad) {
    if(!t||t->root||t->nodes||t->leaves||t->retained_count||t->poisoned) return false;
    *t=nested_ept_sparse{};
    if(!ops||!ops->alloc||!ops->free||!ops->flush||maxphys<12||maxphys>48) return false;
    t->ops=*ops;t->context=context;t->maxphys=maxphys;t->hardware_ad=hardware_ad;
    t->root=new_node(t);
    if(!t->root) {
        if(!t->retained_count&&!t->poisoned) *t=nested_ept_sparse{};
        return false;
    }
    t->nodes=t->root;t->eptp=t->root->table.hpa|(hardware_ad?0x5e:0x1e);
    /* A recycled root HPA can name an old cached EPT context. Retain all
     * ownership if initial invalidation fails, just as after publication. */
    if(!t->ops.flush(t->context,t->eptp)) {t->poisoned=true;return false;}
    t->generation=1;
    return true;
}
bool nested_ept_sparse_set_typed_admission(struct nested_ept_sparse *t,
    nested_sparse_typed_admit_fn admit,void *context) {
    if(!t||!t->root||t->poisoned||!admit||t->typed_admit||t->generation!=1||
       t->leaves||t->fill_count)return false;
    t->typed_admit=admit;t->typed_context=context;return true;
}
bool nested_ept_sparse_set_typed_admission_pat(struct nested_ept_sparse *t,nested_sparse_typed_admit_fn fn,void *ctx){
    if(!nested_ept_sparse_set_typed_admission(t,fn,ctx))return false;
    t->typed_allow_pat=true;return true;
}
bool nested_ept_sparse_set_typed_admission_wt(struct nested_ept_sparse *t,nested_sparse_typed_admit_fn fn,void *ctx){
    if(!nested_ept_sparse_set_typed_admission(t,fn,ctx))return false;
    t->typed_allow_wt=true;return true;
}
bool nested_ept_sparse_set_typed_admission_atomic_uc(struct nested_ept_sparse *t,nested_sparse_typed_admit_fn fn,void *ctx){
    if(!t||!t->hardware_ad||!nested_ept_sparse_set_typed_admission(t,fn,ctx))return false;
    t->typed_atomic_uc=true;return true;
}
static bool memory_admitted(const struct nested_ept_sparse *t,
    const struct nested_ept_result *r) {
    if(!r)return false;
    if(!t->typed_admit)
        return !r->memory_explicit || (r->leaf_type==6&&r->ignore_pat&&r->walk_type==6);
    if(!r->memory_explicit || r->walk_type!=6 || (!r->ignore_pat&&!t->typed_allow_pat) ||
       (r->leaf_type!=0&&r->leaf_type!=6&&!(r->leaf_type==4&&t->typed_allow_wt&&r->ignore_pat)) || (r->leaf_type!=6&&t->hardware_ad&&!(t->typed_atomic_uc&&r->leaf_type==0&&r->ignore_pat&&!(r->effective12&4)&&!(r->effective02&4))))return false;
    return t->typed_admit(t->typed_context,r);
}
static uint64_t memory_flags(const struct nested_ept_result *r) {
    return r->memory_explicit?((uint64_t)r->leaf_type<<3)|(r->ignore_pat?0x40:0):0x30;
}
enum nested_sparse_fill nested_ept_sparse_fill(struct nested_ept_sparse *t,
    uint64_t gpa,const struct nested_ept_result *r) {
    return nested_ept_sparse_fill_tracked(t,gpa,r,false);
}
enum nested_sparse_fill nested_ept_sparse_fill_tracked(struct nested_ept_sparse *t,
    uint64_t gpa,const struct nested_ept_result *r,bool trap_write) {
    if(!t||!t->root) return NESTED_SPARSE_INVALID;
    if(t->poisoned) return NESTED_SPARSE_POISONED;
    if(!r||!address_ok(t,gpa)||r->status!=NESTED_EPT_OK||!r->leaf_resolved||
       !address_ok(t,r->l1_gpa)||!address_ok(t,r->hpa)||
       !perm_ok(r->effective12)||!perm_ok(r->effective02)||
       (r->effective02&~r->effective12)||t->fill_count==UINT64_MAX||
       (trap_write&&(!t->hardware_ad||!(r->effective02&2))))
        return NESTED_SPARSE_INVALID;
    if(!memory_admitted(t,r))return NESTED_SPARSE_INVALID;
    struct nested_sparse_node *current=t->root,*staged=NULL;
    uint64_t *publish_slot=NULL,publish_value=0;
    for(unsigned depth=0;depth<3;depth++) {
        unsigned shift=39-9*depth,index=(unsigned)((gpa>>shift)&511);
        uint64_t *slot=&((uint64_t *)current->table.view)[index];
        if(*slot) {
            if(((*slot&4095)&~(t->hardware_ad?UINT64_C(0x100):0))!=7) {release_or_quarantine_staged(t,staged);return NESTED_SPARSE_INVALID;}
            current=find_node(t,*slot&~UINT64_C(4095));
            if(!current) {release_or_quarantine_staged(t,staged);return NESTED_SPARSE_INVALID;}
        } else {
            struct nested_sparse_node *n=new_node(t);
            if(!n) {release_or_quarantine_staged(t,staged);return NESTED_SPARSE_OOM;}
            n->next=staged;staged=n;
            if(!publish_slot) {publish_slot=slot;publish_value=n->table.hpa|7;}
            else *slot=n->table.hpa|7; /* slot belongs only to offline nodes */
            current=n;
        }
    }
    uint64_t *leaf_slot=&((uint64_t *)current->table.view)[(gpa>>12)&511];
    if(*leaf_slot) {
        release_or_quarantine_staged(t,staged);
        for(struct nested_sparse_leaf *p=t->leaves;p;p=p->next)
            if(p->gpa==gpa) return NESTED_SPARSE_EXISTS;
        return NESTED_SPARSE_INVALID;
    }
    struct nested_sparse_page meta;
    if(!alloc_page(t,&meta)) {release_or_quarantine_staged(t,staged);return NESTED_SPARSE_OOM;}
    auto *leaf=static_cast<nested_sparse_leaf *>(meta.view);
    *leaf=nested_sparse_leaf{};leaf->self=meta;leaf->gpa=gpa;leaf->resolved=*r;leaf->next=t->leaves;
    leaf->tracked=trap_write;leaf->installedperm=(uint8_t)(r->effective02&~(trap_write?2u:0u));
    /* Everything has validated/allocated. Own every page BEFORE publication.
     * Cache stays uncommitted until the flush succeeds. */
    t->leaves=leaf;
    while(staged) {
        struct nested_sparse_node *next=staged->next;
        staged->next=t->nodes;t->nodes=staged;staged=next;
    }
    *leaf_slot=r->hpa|leaf->installedperm|memory_flags(r);
    if(publish_slot) *publish_slot=publish_value;
    if(!t->ops.flush(t->context,t->eptp)) {
        t->poisoned=true;return NESTED_SPARSE_FLUSH_FAILED;
    }
    leaf->committed=true;t->fill_count++;
    return NESTED_SPARSE_OK;
}
static bool cached_path_matches(const struct nested_ept_sparse *t,uint64_t gpa,
    const struct nested_sparse_leaf *cached,uint64_t **slot_out) {
    const struct nested_ept_result *r=&cached->resolved;
    if(!memory_admitted(t,r))return false;
    const struct nested_sparse_node *node=t->root;
    if(t->eptp!=(node->table.hpa|(t->hardware_ad?0x5e:0x1e))) return false;
    for(unsigned depth=0;depth<3;depth++) {
        uint64_t entry=((const uint64_t *)node->table.view)[(gpa>>(39-9*depth))&511];
        entry&=~(t->hardware_ad?UINT64_C(0x100):0);
        if((entry&4095)!=7) return false;
        const struct nested_sparse_node *next=NULL;
        /* Only allocator-owned metadata supplies host views. Never cast the
         * HPA from a hardware entry into a host pointer. */
        for(const struct nested_sparse_node *n=t->nodes;n;n=n->next)
            if(entry==(n->table.hpa|7)) {next=n;break;}
        if(!next) return false;
        node=next;
    }
    uint64_t *slot=&((uint64_t *)node->table.view)[(gpa>>12)&511];
    uint64_t leaf=*slot&~(t->hardware_ad?UINT64_C(0x300):0);
    if(leaf!=(r->hpa|cached->installedperm|memory_flags(r))) return false;
    if(slot_out) *slot_out=slot;
    return true;
}
enum nested_sparse_lookup nested_ept_sparse_lookup(const struct nested_ept_sparse *t,
    uint64_t gpa,uint8_t access,struct nested_ept_result *result) {
    if(!t||!t->root||!result||!access||(access&~7u)||gpa>=(UINT64_C(1)<<t->maxphys))
        return NESTED_SPARSE_BAD_LOOKUP;
    if(t->poisoned) return NESTED_SPARSE_LOOKUP_POISONED;
    uint64_t page=gpa&~UINT64_C(4095);
    for(const struct nested_sparse_leaf *p=t->leaves;p;p=p->next) if(p->gpa==page&&p->committed) {
        if(!cached_path_matches(t,gpa,p,NULL)) return NESTED_SPARSE_BAD_LOOKUP;
        struct nested_ept_result r=p->resolved;
        r.l1_gpa+=gpa&4095;r.hpa+=gpa&4095;
        if((r.effective12&access)!=access) r.status=NESTED_EPT_L1_DENIED;
        else if((r.effective02&access)!=access) r.status=NESTED_EPT_L0_BACKING_DENIED;
        else r.status=NESTED_EPT_OK;
        *result=r;return NESTED_SPARSE_HIT;
    }
    return NESTED_SPARSE_MISS;
}
bool nested_ept_sparse_query_tracking(const struct nested_ept_sparse *t,uint64_t gpa,
    bool *tracked) {
    if(!t||!t->root||t->poisoned||!tracked||gpa>=(UINT64_C(1)<<t->maxphys)) return false;
    for(const struct nested_sparse_leaf *p=t->leaves;p;p=p->next)
        if(p->gpa==(gpa&~UINT64_C(4095))&&p->committed) {
            if(!cached_path_matches(t,gpa,p,NULL)) return false;
            *tracked=p->tracked;
            return true;
        }
    return false;
}
bool nested_ept_sparse_promote_write(struct nested_ept_sparse *t,uint64_t gpa) {
    if(!t||!t->root||t->poisoned||!t->hardware_ad||gpa>=(UINT64_C(1)<<t->maxphys)) return false;
    for(struct nested_sparse_leaf *p=t->leaves;p;p=p->next)
        if(p->gpa==(gpa&~UINT64_C(4095))&&p->committed) {
            uint64_t *slot;
            if(!p->tracked||!(p->resolved.effective02&2)||
               !cached_path_matches(t,gpa,p,&slot)) return false;
            *slot=(*slot&~UINT64_C(7))|p->resolved.effective02;
            if(!t->ops.flush(t->context,t->eptp)) {t->poisoned=true;return false;}
            p->installedperm=p->resolved.effective02;
            p->tracked=false;
            return true;
        }
    return false;
}
bool nested_ept_sparse_reset_guarded(struct nested_ept_sparse *t,
    nested_sparse_retire_fn receipt,void *context) {
    if(!t||!t->root||t->poisoned||t->generation==UINT64_MAX) return false;
    zero_table(t->root);
    if(!t->ops.flush(t->context,t->eptp)) {t->poisoned=true;return false;}
    if(receipt&&!receipt(context,t)) {t->poisoned=true;return false;}
    const bool leaves_ok=free_leaves(t);
    /* Root may sit anywhere in the ownership list after staged publication. */
    const bool nodes_ok=free_nodes(t,&t->nodes,t->root);
    if(!leaves_ok||!nodes_ok) {t->poisoned=true;return false;}
    t->root->next=NULL;t->nodes=t->root;t->generation++;t->fill_count=0;
    return true;
}
bool nested_ept_sparse_reset(struct nested_ept_sparse *t) {
    return nested_ept_sparse_reset_guarded(t,NULL,NULL);
}
bool nested_ept_sparse_destroy_guarded(struct nested_ept_sparse *t,
    nested_sparse_retire_fn receipt,void *context) {
    if(!t) return false;
    if(!t->root&&!t->nodes&&!t->leaves&&!t->retained_count) return !t->poisoned;
    if(!t->ops.free) return false;
    if(t->root&&t->eptp) {
        if(!t->ops.flush(t->context,t->eptp)) {t->poisoned=true;return false;}
        if(receipt&&!receipt(context,t)) {t->poisoned=true;return false;}
        t->eptp=0;
    }
    bool ok=free_leaves(t);
    ok=free_nodes(t,&t->nodes,t->root)&&ok;
    if(ok&&t->root) {
        ok=free_nodes(t,&t->nodes,NULL);
        if(ok) t->root=NULL;
    }
    ok=free_retained_pages(t)&&ok;
    if(!ok) {t->poisoned=true;return false;}
    *t=nested_ept_sparse{};
    return true;
}

struct nested_ept_result nested_sparse_walk_access(struct nested_ept_result r,uint8_t access) {
    if(!access||(access&~7u)) {r.status=NESTED_EPT_MALFORMED_UNSUPPORTED;return r;}
    if(r.status!=NESTED_EPT_OK)return r;
    if((r.effective12&access)!=access)r.status=NESTED_EPT_L1_DENIED;
    else if((r.effective02&access)!=access)r.status=NESTED_EPT_L0_BACKING_DENIED;
    return r;
}

bool nested_ept_sparse_destroy(struct nested_ept_sparse *t) {
    return nested_ept_sparse_destroy_guarded(t,NULL,NULL);
}
