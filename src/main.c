/* مستخرج عرّبها 6 — تطبيق ويندوز أصلي ملف واحد، بلا اعتماديات ثقيلة.
   قراءة ونسخ فقط: لا يعدّل ملفات اللعبة. الرفع اختياري بعد معاينة وموافقة،
   وحزمته نصوص لغة المصدر فقط مضغوطة بحد 10MB، بلا ملفات خام أو تنفيذية.
   الوضع الذكي (افتراضي): يحلّل ملفات Unity العميقة محليًا ويستخرج النصوص
   فقط (TextAssets وجداول I2) في حزمة صغيرة texts.json/csv بدل الأصول الخام.
   عند تعذر التحليل أو عدم العثور على نصوص يرجع تلقائيًا للمسار الخام
   (نسخ .assets وAssetBundles مقسمة أجزاء ZIP) مع بيان السبب في التقرير.
   كل الناتج داخل مجلد واحد في مكان حفظ يختاره المستخدم (الافتراضي سطح المكتب). */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <ctype.h>
#include <stdarg.h>

#define MAX_FILE_BYTES   (5u*1024u*1024u)
#define PART_CAP_BYTES   (24u*1024u*1024u)
#define CHUNK_BYTES      (20u*1024u*1024u)
#define MAX_DEPTH 9
#define MAX_FILES 60000

/* ---------- تحويلات نصية ---------- */
static wchar_t* u8w(const char* s){
    int n=MultiByteToWideChar(CP_UTF8,0,s,-1,NULL,0);
    wchar_t* w=malloc((n+1)*sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8,0,s,-1,w,n+1);
    return w;
}
static char* wu8(const wchar_t* w){
    int n=WideCharToMultiByte(CP_UTF8,0,w,-1,NULL,0,NULL,NULL);
    char* s=malloc(n+1);
    WideCharToMultiByte(CP_UTF8,0,w,-1,s,n+1,NULL,NULL);
    return s;
}
static wchar_t* wdup(const wchar_t* s){ size_t n=wcslen(s)+1; wchar_t* d=malloc(n*sizeof(wchar_t)); memcpy(d,s,n*sizeof(wchar_t)); return d; }
static void wlower(wchar_t* s){ for(;*s;s++) *s=towlower(*s); }

/* ---------- بنية الملفات ---------- */
typedef struct { wchar_t* rel; unsigned long long size; int candidate; int priority; int deep; } Entry;
static Entry* g_entries=NULL; static int g_count=0, g_cap=0;
static unsigned long long g_total_size=0;

static void add_entry(const wchar_t* rel, unsigned long long size){
    if(g_count>=MAX_FILES) return;
    if(g_count>=g_cap){ g_cap=g_cap?g_cap*2:1024; g_entries=realloc(g_entries,g_cap*sizeof(Entry)); }
    g_entries[g_count].rel=wdup(rel);
    g_entries[g_count].size=size;
    g_entries[g_count].candidate=0;
    g_entries[g_count].priority=99;
    g_entries[g_count].deep=0;
    g_count++; g_total_size+=size;
}

static int has_ext(const wchar_t* lower, const wchar_t* ext){
    size_t a=wcslen(lower), b=wcslen(ext);
    return a>b && wcscmp(lower+a-b,ext)==0;
}
static int contains_w(const wchar_t* hay, const wchar_t* needle){ return wcsstr(hay,needle)!=NULL; }

/* تصنيف ملف: مرشح نص/توطين أو أصل Unity عميق؟ وأولويته (الأصغر أهم) */
static int is_level_name(const wchar_t* base){
    if(wcsncmp(base,L"level",5)!=0) return 0;
    const wchar_t* p=base+5;
    if(!iswdigit(*p)) return 0;
    while(iswdigit(*p)) p++;
    return *p==0 || !wcscmp(p,L".assets");
}
static void classify(Entry* e){
    wchar_t* low=wdup(e->rel); wlower(low);
    for(wchar_t* p=low;*p;p++) if(*p==L'\\') *p=L'/';
    const wchar_t* base=wcsrchr(low,L'/');
    base=base?base+1:low;
    /* استبعاد صريح لما لا يفيد التعريب أبدًا */
    if(contains_w(low,L"monobleedingedge/")||has_ext(low,L".chroma")||
       has_ext(low,L".manifest")||has_ext(low,L".mdb")){
        free(low); return;
    }
    /* ملفات Unity العميقة: النصوص تسكنها (TextAssets وبيانات التوطين)،
       بينما الصور والصوت في .resS و.resource فتبقى خارجًا */
    int in_data = contains_w(low,L"_data/");
    int in_bundles = contains_w(low,L"/assetbundles/");
    int no_ext = wcschr(base,L'.')==NULL;
    int deep = 0, deep_pri = 99;
    if(in_data && !has_ext(low,L".ress") && !has_ext(low,L".resource")){
        if(!wcscmp(base,L"resources.assets")){ deep=1; deep_pri=1; }
        else if(wcsncmp(base,L"sharedassets",12)==0 && has_ext(low,L".assets")){ deep=1; deep_pri=2; }
        else if(!wcscmp(base,L"globalgamemanagers")||!wcscmp(base,L"globalgamemanagers.assets")){ deep=1; deep_pri=3; }
        else if(is_level_name(base)){ deep=1; deep_pri=4; }
        else if(has_ext(low,L".assets")){ deep=1; deep_pri=5; }
    }
    if(in_bundles && (no_ext||has_ext(low,L".bundle")||has_ext(low,L".unity3d")||has_ext(low,L".assets"))){
        deep=1; deep_pri=6;
    }
    if(has_ext(low,L".bundle")||has_ext(low,L".unity3d")){ deep=1; if(deep_pri>6) deep_pri=6; }
    if(deep && e->size>0){
        e->candidate=1; e->deep=1; e->priority=deep_pri;
        free(low); return;
    }
    static const wchar_t* exts[]={L".txt",L".json",L".xml",L".csv",L".cfg",L".ini",
        L".po",L".pot",L".properties",L".yaml",L".yml",L".toml",L".lng",L".lang",
        L".strings",L".resx",L".locres",L".locmeta",L".gi",L".vdf",NULL};
    int text_ext=0;
    for(int i=0;exts[i];i++) if(has_ext(low,exts[i])){ text_ext=1; break; }
    int loc_path = contains_w(low,L"/lang/")||contains_w(low,L"localization")||
                   contains_w(low,L"/dialog/")||contains_w(low,L"/locale")||
                   contains_w(low,L"streamingassets")||contains_w(low,L"/text/")||
                   contains_w(low,L"resource/localization");
    /* استبعاد صريح للأصول الكبيرة والثنائيات حتى لو في مجلد توطين */
    static const wchar_t* bad[]={L".assets",L".ress",L".resource",L".bundle",L".pak",L".utoc",L".ucas",
        L".dll",L".exe",L".png",L".jpg",L".jpeg",L".tga",L".dds",L".wav",L".mp3",L".ogg",
        L".bank",L".fsb",L".mp4",L".bk2",L".uasset",L".uexp",L".umap",NULL};
    int bad_ext=0;
    for(int i=0;bad[i];i++) if(has_ext(low,bad[i])){ bad_ext=1; break; }
    if(!bad_ext && (text_ext||loc_path) && e->size<=MAX_FILE_BYTES && e->size>0){
        e->candidate=1;
        if(has_ext(low,L".locres")) e->priority=0;
        else if(loc_path) e->priority=7;
        else e->priority=8;
    }
    free(low);
}

static void walk(const wchar_t* root, const wchar_t* rel_dir, int depth){
    if(depth>MAX_DEPTH || g_count>=MAX_FILES) return;
    wchar_t pattern[MAX_PATH*2];
    if(rel_dir[0]) _snwprintf(pattern,MAX_PATH*2,L"%s\\%s\\*",root,rel_dir);
    else _snwprintf(pattern,MAX_PATH*2,L"%s\\*",root);
    WIN32_FIND_DATAW fd;
    HANDLE h=FindFirstFileW(pattern,&fd);
    if(h==INVALID_HANDLE_VALUE) return;
    do{
        if(!wcscmp(fd.cFileName,L".")||!wcscmp(fd.cFileName,L"..")) continue;
        wchar_t rel[MAX_PATH*2];
        if(rel_dir[0]) _snwprintf(rel,MAX_PATH*2,L"%s\\%s",rel_dir,fd.cFileName);
        else _snwprintf(rel,MAX_PATH*2,L"%s",fd.cFileName);
        if(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY){
            /* تخطي مجلدات ضخمة لا نص فيها عادة */
            wchar_t* low=wdup(fd.cFileName); wlower(low);
            int skip = !wcscmp(low,L"movies")||!wcscmp(low,L"video")||!wcscmp(low,L"videos");
            free(low);
            if(!skip) walk(root,rel,depth+1);
        }else{
            unsigned long long sz=((unsigned long long)fd.nFileSizeHigh<<32)|fd.nFileSizeLow;
            add_entry(rel,sz);
        }
    }while(FindNextFileW(h,&fd));
    FindClose(h);
}

/* ---------- كشف المحرك ---------- */
static const char* detect_engine(void){
    int unity_mono=0, unity_il2=0, unreal=0, source2=0, renpy=0, rpg=0, gm=0, godot=0;
    for(int i=0;i<g_count;i++){
        wchar_t* low=wdup(g_entries[i].rel); wlower(low);
        for(wchar_t* p=low;*p;p++) if(*p==L'\\') *p=L'/';
        if(contains_w(low,L"gameassembly.dll")||contains_w(low,L"il2cpp_data/")) unity_il2=1;
        if(contains_w(low,L"_data/managed/")||contains_w(low,L"unityplayer.dll")) unity_mono=1;
        if(has_ext(low,L".pak")||has_ext(low,L".utoc")||has_ext(low,L".locres")||contains_w(low,L"content/paks/")) unreal=1;
        if(has_ext(low,L".gi")||contains_w(low,L"resource/localization/")) source2=1;
        if(has_ext(low,L".rpa")||has_ext(low,L".rpy")) renpy=1;
        if(has_ext(low,L".rvdata2")||contains_w(low,L"www/data/")) rpg=1;
        if(contains_w(low,L"data.win")) gm=1;
        if(has_ext(low,L".pck")||contains_w(low,L"project.godot")) godot=1;
        free(low);
    }
    if(source2) return "Source 2";
    if(unity_il2) return "Unity (IL2CPP)";
    if(unity_mono) return "Unity (Mono)";
    if(unreal) return "Unreal Engine";
    if(renpy) return "Ren'Py";
    if(rpg) return "RPG Maker";
    if(gm) return "GameMaker";
    if(godot) return "Godot";
    return "غير معروف";
}

/* ---------- سلسلة نصية نامية ---------- */
typedef struct { char* buf; size_t len, cap; } Str;
static void str_addn(Str* s, const char* t, size_t n){
    if(s->len+n+1>s->cap){ size_t nc=(s->len+n+1)*2+1024; s->buf=realloc(s->buf,nc); s->cap=nc; }
    memcpy(s->buf+s->len,t,n); s->len+=n; s->buf[s->len]=0;
}
static void str_add(Str* s, const char* t){ str_addn(s,t,strlen(t)); }
static void str_addf(Str* s, const char* fmt, ...){
    va_list ap; va_start(ap,fmt);
    va_list ap2; va_copy(ap2,ap);
    int need=vsnprintf(NULL,0,fmt,ap);
    va_end(ap);
    if(need<0){ va_end(ap2); return; }
    char* tmp=malloc(need+1);
    vsnprintf(tmp,need+1,fmt,ap2);
    va_end(ap2);
    str_addn(s,tmp,need);
    free(tmp);
}
static void str_free(Str* s){ free(s->buf); s->buf=NULL; s->len=s->cap=0; }
static const char* str_or_empty(Str* s){ return s->buf?s->buf:""; }

/* هروب JSON لنص UTF-8 (بايتات غير صالحة تُكتب \u00XX حتى لا يفسد الملف) */
static void json_escape_to(Str* o, const unsigned char* s, size_t n){
    for(size_t i=0;i<n;i++){
        unsigned char c=s[i];
        if(c=='"'||c=='\\'){ char t[3]={'\\',(char)c,0}; str_add(o,t); }
        else if(c=='\n') str_add(o,"\\n");
        else if(c=='\r') str_add(o,"\\r");
        else if(c=='\t') str_add(o,"\\t");
        else if(c=='\b') str_add(o,"\\b");
        else if(c=='\f') str_add(o,"\\f");
        else if(c<0x20) str_addf(o,"\\u%04x",c);
        else str_addn(o,(const char*)s+i,1);
    }
}
static char* json_escape(const char* s){
    Str o={0}; json_escape_to(&o,(const unsigned char*)s,strlen(s));
    if(!o.buf) return strdup("");
    return o.buf;
}
static void csv_field_to(Str* o, const unsigned char* s, size_t n){
    str_add(o,"\"");
    for(size_t i=0;i<n;i++){
        if(s[i]=='"') str_add(o,"\"\"");
        else str_addn(o,(const char*)s+i,1);
    }
    str_add(o,"\"");
}

/* تحقق UTF-8 صارم (يرفض التسلسلات المفرطة والبدائل) */
static int valid_utf8(const unsigned char* s, size_t n){
    size_t i=0;
    while(i<n){
        unsigned char c=s[i];
        if(c<0x80){ i++; continue; }
        int cont; unsigned long cp, minv;
        if((c&0xE0)==0xC0){ cont=1; cp=c&0x1F; minv=0x80; }
        else if((c&0xF0)==0xE0){ cont=2; cp=c&0x0F; minv=0x800; }
        else if((c&0xF8)==0xF0){ cont=3; cp=c&0x07; minv=0x10000; }
        else return 0;
        if(i+cont>=n+1) return 0;
        for(int k=1;k<=cont;k++){
            if((s[i+k]&0xC0)!=0x80) return 0;
            cp=(cp<<6)|(s[i+k]&0x3F);
        }
        if(cp<minv||cp>0x10FFFF||(cp>=0xD800&&cp<=0xDFFF)) return 0;
        i+=cont+1;
    }
    return 1;
}

/* ---------- CRC32 و Deflate (Huffman ثابت) و ZIP ---------- */
static unsigned long crc_table[256]; static int crc_ready=0;
static unsigned long crc32_update(unsigned long c, const unsigned char* buf, size_t len){
    if(!crc_ready){
        for(int n=0;n<256;n++){ unsigned long x=n; for(int k=0;k<8;k++) x=x&1?0xEDB88320UL^(x>>1):x>>1; crc_table[n]=x; }
        crc_ready=1;
    }
    for(size_t i=0;i<len;i++) c=crc_table[(c^buf[i])&0xFF]^(c>>8);
    return c;
}
static unsigned long crc32_of(const unsigned char* buf, size_t len){
    return crc32_update(0xFFFFFFFFUL,buf,len)^0xFFFFFFFFUL;
}
static void put16(FILE* f, unsigned v){ unsigned char b[2]={v&0xFF,(v>>8)&0xFF}; fwrite(b,1,2,f); }
static void put32(FILE* f, unsigned long v){ unsigned char b[4]={v&0xFF,(v>>8)&0xFF,(v>>16)&0xFF,(v>>24)&0xFF}; fwrite(b,1,4,f); }

/* ضاغط Deflate بهوفمان ثابت وLZ77 بجدول تجزئة؛ يعيد NULL إن لم يصغر الناتج */
typedef struct { unsigned char* buf; size_t len, cap; unsigned bitbuf; int bitcnt; } BitW;
static void bw_bits(BitW* w, unsigned code, int len){
    w->bitbuf |= code<<w->bitcnt; w->bitcnt+=len;
    while(w->bitcnt>=8){
        if(w->len+1>w->cap){ w->cap=w->cap?w->cap*2:65536; w->buf=realloc(w->buf,w->cap); }
        w->buf[w->len++]=(unsigned char)(w->bitbuf&0xFF);
        w->bitbuf>>=8; w->bitcnt-=8;
    }
}
static void bw_code(BitW* w, unsigned code, int len){ /* أكواد هوفمان تُكتب معكوسة البتات */
    unsigned rev=0;
    for(int i=0;i<len;i++){ rev=(rev<<1)|((code>>i)&1); }
    bw_bits(w,rev,len);
}
static void bw_lit(BitW* w, int sym){
    if(sym<144) bw_code(w,0x30+sym,8);
    else if(sym<256) bw_code(w,0x190+(sym-144),9);
    else if(sym<280) bw_code(w,sym-256,7);
    else bw_code(w,0xC0+(sym-280),8);
}
static const int len_base[29]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const int len_extra[29]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const int dist_base[30]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const int dist_extra[30]={0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
static unsigned char* deflate_fixed(const unsigned char* in, size_t n, size_t* out_len){
    if(n<128) return NULL;
    BitW w={0};
    bw_bits(&w,1,1); /* BFINAL */
    bw_bits(&w,1,2); /* BTYPE=01 ثابت */
    enum { HSIZE=16384 };
    int* head=malloc(HSIZE*sizeof(int));
    int* prev=malloc((n+1)*sizeof(int));
    if(!head||!prev){ free(head); free(prev); return NULL; }
    for(int i=0;i<HSIZE;i++) head[i]=-1;
    size_t i=0;
    while(i<n){
        int best_len=0, best_dist=0;
        if(i+3<=n){
            unsigned h=((unsigned)in[i]<<10)^((unsigned)in[i+1]<<5)^(unsigned)in[i+2];
            h=(h*2654435761u)>>(32-14);
            int cand=head[h];
            int chain=0;
            size_t maxlen=n-i>258?258:n-i;
            while(cand>=0 && i-(size_t)cand<=32768 && chain<64){
                size_t l=0;
                while(l<maxlen && in[cand+l]==in[i+l]) l++;
                if(l>=3 && (int)l>best_len){ best_len=(int)l; best_dist=(int)(i-cand); if(l>=maxlen) break; }
                cand=prev[cand]; chain++;
            }
            prev[i]=head[h]; head[h]=(int)i;
        }
        if(best_len>=3){
            int sym=28;
            while(sym>0 && len_base[sym]>best_len) sym--;
            bw_lit(&w,257+sym);
            if(len_extra[sym]) bw_bits(&w,best_len-len_base[sym],len_extra[sym]);
            int dsym=29;
            while(dsym>0 && dist_base[dsym]>best_dist) dsym--;
            bw_code(&w,dsym,5);
            if(dist_extra[dsym]) bw_bits(&w,best_dist-dist_base[dsym],dist_extra[dsym]);
            /* إدخال مواضع وسيطة في الجدول لتحسين المطابقات اللاحقة */
            for(int k=1;k<best_len && i+k+3<=n;k++){
                size_t p=i+k;
                unsigned h=((unsigned)in[p]<<10)^((unsigned)in[p+1]<<5)^(unsigned)in[p+2];
                h=(h*2654435761u)>>(32-14);
                prev[p]=head[h]; head[h]=(int)p;
            }
            i+=best_len;
        }else{
            bw_lit(&w,in[i]);
            i++;
        }
        if(w.len>=n){ free(head); free(prev); free(w.buf); return NULL; }
    }
    bw_lit(&w,256);
    if(w.bitcnt>0){
        if(w.len+1>w.cap){ w.cap=w.cap?w.cap*2:65536; w.buf=realloc(w.buf,w.cap); }
        w.buf[w.len++]=(unsigned char)(w.bitbuf&0xFF);
    }
    free(head); free(prev);
    if(w.len>=n){ free(w.buf); return NULL; }
    *out_len=w.len;
    return w.buf;
}

typedef struct { char* name; unsigned long crc; unsigned long size; unsigned long csize; unsigned long offset; int method; } ZipItem;

/* عنصر إخراج: ملف (أو قطعة منه) أو بيانات في الذاكرة */
typedef struct {
    char* name;              /* اسم داخل ZIP */
    Entry* e;                /* ملف مصدر أو NULL للذاكرة */
    unsigned long long offset;
    unsigned long long length;
    int chunk_idx, chunk_count;
    char* mem;               /* بيانات مولّدة (نصوص/تقارير) */
    size_t mem_len;
    int mem_owned;
} Item;

static int stream_slice(const wchar_t* full, unsigned long long offset,
                        unsigned long long length, FILE* out, unsigned long* crc_out){
    FILE* in=_wfopen(full,L"rb");
    if(!in) return 0;
    if(_fseeki64(in,(long long)offset,SEEK_SET)!=0){ fclose(in); return 0; }
    unsigned char buf[65536];
    unsigned long crc=0xFFFFFFFFUL;
    unsigned long long left=length;
    while(left>0){
        size_t want=left>sizeof(buf)?sizeof(buf):(size_t)left;
        size_t got=fread(buf,1,want,in);
        if(got==0){ fclose(in); return 0; }
        crc=crc32_update(crc,buf,got);
        if(out) fwrite(buf,1,got,out);
        left-=got;
    }
    fclose(in);
    if(crc_out) *crc_out=crc^0xFFFFFFFFUL;
    return 1;
}
static unsigned char* read_slice_mem(const wchar_t* full, unsigned long long offset, size_t length){
    FILE* in=_wfopen(full,L"rb");
    if(!in) return NULL;
    if(_fseeki64(in,(long long)offset,SEEK_SET)!=0){ fclose(in); return NULL; }
    unsigned char* buf=malloc(length?length:1);
    size_t got=fread(buf,1,length,in);
    fclose(in);
    if(got!=length){ free(buf); return NULL; }
    return buf;
}

#define ZIP_DEFLATE_MAX (48u*1024u*1024u)
static int zip_write(const wchar_t* zip_path, const wchar_t* game_root,
                     Item* items, int n_items,
                     const char* report_txt, const char* report_json){
    FILE* f=_wfopen(zip_path,L"wb");
    if(!f) return 0;
    ZipItem* zi=calloc(n_items+2,sizeof(ZipItem));
    int zi_n=0;
    /* التقارير أولًا كعناصر ذاكرة */
    Item rep[2]; memset(rep,0,sizeof(rep));
    rep[0].name="_arabha-report.txt"; rep[0].mem=(char*)report_txt; rep[0].mem_len=strlen(report_txt);
    rep[1].name="_arabha-report.json"; rep[1].mem=(char*)report_json; rep[1].mem_len=strlen(report_json);
    for(int pass=0;pass<2;pass++){
        Item* list = pass==0?rep:items;
        int count = pass==0?2:n_items;
        for(int i=0;i<count;i++){
            Item* it=&list[i];
            unsigned char* data=NULL; size_t data_len=0; int data_owned=0;
            unsigned long crc=0; unsigned long long total=0;
            wchar_t full[MAX_PATH*2];
            if(it->mem){
                data=(unsigned char*)it->mem; data_len=it->mem_len; total=data_len;
                crc=crc32_of(data,data_len);
            }else{
                _snwprintf(full,MAX_PATH*2,L"%s\\%s",game_root,it->e->rel);
                total=it->length;
                if(it->length<=ZIP_DEFLATE_MAX){
                    data=read_slice_mem(full,it->offset,(size_t)it->length);
                    if(!data) continue;
                    data_len=(size_t)it->length; data_owned=1;
                    crc=crc32_of(data,data_len);
                }else{
                    if(!stream_slice(full,it->offset,it->length,NULL,&crc)) continue;
                }
            }
            size_t clen=0;
            unsigned char* comp=NULL;
            if(data) comp=deflate_fixed(data,data_len,&clen);
            zi[zi_n].name=strdup(it->name);
            zi[zi_n].crc=crc;
            zi[zi_n].size=(unsigned long)total;
            zi[zi_n].csize=(unsigned long)(comp?clen:total);
            zi[zi_n].method=comp?8:0;
            zi[zi_n].offset=(unsigned long)ftell(f);
            put32(f,0x04034b50); put16(f,20); put16(f,0x0800); put16(f,zi[zi_n].method);
            put16(f,0); put16(f,0x21);
            put32(f,zi[zi_n].crc); put32(f,zi[zi_n].csize); put32(f,zi[zi_n].size);
            put16(f,(unsigned)strlen(zi[zi_n].name)); put16(f,0);
            fwrite(zi[zi_n].name,1,strlen(zi[zi_n].name),f);
            if(comp) fwrite(comp,1,clen,f);
            else if(data) fwrite(data,1,data_len,f);
            else stream_slice(full,it->offset,it->length,f,NULL);
            free(comp);
            if(data_owned) free(data);
            zi_n++;
        }
    }
    unsigned long cd_start=(unsigned long)ftell(f);
    for(int i=0;i<zi_n;i++){
        put32(f,0x02014b50); put16(f,20); put16(f,20); put16(f,0x0800); put16(f,zi[i].method);
        put16(f,0); put16(f,0x21);
        put32(f,zi[i].crc); put32(f,zi[i].csize); put32(f,zi[i].size);
        put16(f,(unsigned)strlen(zi[i].name));
        put16(f,0); put16(f,0); put16(f,0); put16(f,0);
        put32(f,0); put32(f,zi[i].offset);
        fwrite(zi[i].name,1,strlen(zi[i].name),f);
        free(zi[i].name);
    }
    unsigned long cd_size=(unsigned long)ftell(f)-cd_start;
    put32(f,0x06054b50); put16(f,0); put16(f,0);
    put16(f,(unsigned)zi_n); put16(f,(unsigned)zi_n);
    put32(f,cd_size); put32(f,cd_start); put16(f,0);
    fclose(f);
    free(zi);
    return 1;
}

/* ---------- محلّل Unity الذكي: SerializedFile وTextAssets وI2 وAssetBundles ----------
   قراءة محلية فقط: ترويسة الملف وجدول الأنواع والكائنات، ثم استخراج
   TextAssets (class 49) وجداول I2 Localization داخل MonoBehaviour (class 114)
   بدل إرسال ملفات الأصول الخام. عند تعذر تحليل ملف يُبلَّغ السبب ويعود
   المستخرج للمسار الخام لذلك الملف أو كليًا إن لم يوجد أي نص. */

typedef struct { FILE* f; const unsigned char* mem; unsigned long long size; } Src;
static int src_read(Src* s, unsigned long long off, void* buf, size_t len){
    if(off+len>s->size) return 0;
    if(s->mem){ memcpy(buf,s->mem+off,len); return 1; }
    if(_fseeki64(s->f,(long long)off,SEEK_SET)!=0) return 0;
    return fread(buf,1,len,s->f)==len;
}
static unsigned char* src_read_mem(Src* s, unsigned long long off, size_t len){
    unsigned char* buf=malloc(len?len:1);
    if(!buf) return NULL;
    if(!src_read(s,off,buf,len)){ free(buf); return NULL; }
    return buf;
}
static unsigned rd32le(const unsigned char* b){ return b[0]|(b[1]<<8)|(b[2]<<16)|((unsigned)b[3]<<24); }
static unsigned rd32be(const unsigned char* b){ return ((unsigned)b[0]<<24)|(b[1]<<16)|(b[2]<<8)|b[3]; }
static unsigned long long rd64le(const unsigned char* b){
    return (unsigned long long)rd32le(b)|((unsigned long long)rd32le(b+4)<<32);
}
static unsigned long long rd64be(const unsigned char* b){
    return ((unsigned long long)rd32be(b)<<32)|rd32be(b+4);
}

/* مجمّع النصوص المستخرجة */
typedef struct { char* name; char* data; size_t len; char lang[16]; int has_entries; } MemFile;
static Str g_i2_json, g_ta_json, g_csv_rows, g_deep_notes_txt, g_deep_notes_json;
/* نسخة الرفع النحيفة: لغة المصدر فقط وبلا مكرر (en = المختارة، other = احتياط) */
static Str g_slim_en, g_slim_other;
static int g_slim_en_count=0, g_slim_other_count=0;
static char g_source_lang[24]="";
static char** g_slim_seen=NULL; static int g_slim_seen_n=0, g_slim_seen_cap=0;
static int slim_seen_add(const char* key){
    for(int i=0;i<g_slim_seen_n;i++) if(!strcmp(g_slim_seen[i],key)) return 0;
    if(g_slim_seen_n>=g_slim_seen_cap){
        g_slim_seen_cap=g_slim_seen_cap?g_slim_seen_cap*2:1024;
        g_slim_seen=realloc(g_slim_seen,g_slim_seen_cap*sizeof(char*));
    }
    g_slim_seen[g_slim_seen_n++]=strdup(key);
    return 1;
}
static void slim_add(int other,const unsigned char* key,size_t keylen,const char* lang,
                     const char* source,const char* kind,
                     const unsigned char* text,size_t textlen){
    if(textlen==0) return;
    Str dedupe={0};
    str_addf(&dedupe,"%d|",other);
    str_addn(&dedupe,(const char*)key,keylen);
    str_add(&dedupe,"\0");
    str_addn(&dedupe,(const char*)text,textlen);
    int fresh=slim_seen_add(str_or_empty(&dedupe));
    str_free(&dedupe);
    if(!fresh) return;
    Str* out=other?&g_slim_other:&g_slim_en;
    csv_field_to(out,key,keylen); str_add(out,",");
    csv_field_to(out,(const unsigned char*)(lang[0]?lang:"en"),strlen(lang[0]?lang:"en")); str_add(out,",");
    csv_field_to(out,(const unsigned char*)source,strlen(source));
    str_addf(out,",%s,",kind);
    csv_field_to(out,text,textlen);
    str_add(out,"\r\n");
    if(other) g_slim_other_count++; else g_slim_en_count++;
}
static MemFile* g_memfiles=NULL; static int g_nmem=0, g_capmem=0;
static int g_i2_tables=0, g_i2_terms=0, g_ta_kept=0, g_ta_binary=0, g_xml_entries=0;
static int g_bundles_skipped=0, g_bundles_parsed=0, g_ser_parsed=0, g_ser_failed=0;
static unsigned long long g_text_bytes=0;
static void collector_reset(void){
    str_free(&g_i2_json); str_free(&g_ta_json); str_free(&g_csv_rows);
    str_free(&g_slim_en); str_free(&g_slim_other);
    g_slim_en_count=g_slim_other_count=0; g_source_lang[0]=0;
    for(int i=0;i<g_slim_seen_n;i++) free(g_slim_seen[i]);
    free(g_slim_seen); g_slim_seen=NULL; g_slim_seen_n=g_slim_seen_cap=0;
    str_free(&g_deep_notes_txt); str_free(&g_deep_notes_json);
    for(int i=0;i<g_nmem;i++){ free(g_memfiles[i].name); free(g_memfiles[i].data); }
    free(g_memfiles); g_memfiles=NULL; g_nmem=g_capmem=0;
    g_i2_tables=g_i2_terms=g_ta_kept=g_ta_binary=g_xml_entries=0;
    g_bundles_skipped=g_bundles_parsed=g_ser_parsed=g_ser_failed=0;
    g_text_bytes=0;
}
static void add_memfile(const char* name, const unsigned char* data, size_t len,
                        const char* lang, int has_entries){
    if(g_nmem>=g_capmem){ g_capmem=g_capmem?g_capmem*2:64; g_memfiles=realloc(g_memfiles,g_capmem*sizeof(MemFile)); }
    g_memfiles[g_nmem].name=strdup(name);
    g_memfiles[g_nmem].data=malloc(len?len:1);
    memcpy(g_memfiles[g_nmem].data,data,len);
    g_memfiles[g_nmem].len=len;
    _snprintf(g_memfiles[g_nmem].lang,sizeof(g_memfiles[g_nmem].lang),"%s",lang?lang:"");
    g_memfiles[g_nmem].has_entries=has_entries;
    g_nmem++;
}
static void deep_note(const char* source, const char* status){
    str_addf(&g_deep_notes_txt,"- %s: %s\r\n",source,status);
    char* es=json_escape(source); char* et=json_escape(status);
    str_addf(&g_deep_notes_json,"%s\n    {\"source\": \"%s\", \"status\": \"%s\"}",
             g_deep_notes_json.len?",":"",es,et);
    free(es); free(et);
}

/* سلسلة Unity: طول i32 + بايتات + حشو لمضاعفات 4 */
static int rd_unity_string(const unsigned char* b, size_t len, size_t pos,
                           const unsigned char** out, int* out_len, size_t* next){
    if(pos+4>len) return 0;
    int n=(int)rd32le(b+pos);
    if(n<0||n>64*1024*1024) return 0;
    if(pos+4+(size_t)n>len) return 0;
    *out=b+pos+4; *out_len=n;
    *next=(pos+4+n+3)&~(size_t)3;
    if(*next>len && pos+4+n!=len) return 0;
    if(*next>len) *next=len;
    return 1;
}

/* تخمين لغة TextAsset من بادئة اسمه (EN_WEAPONS, ZH_CN_CARDS...) */
static const char* guess_lang(const char* name, char* buf, size_t cap){
    static const char* codes[]={"EN","AR","FR","DE","ES","IT","PT","RU","PL","CS","CZ","UK","TR","KO","JA","ZH","NL","SV","DA","FI","NO","HU","RO","BG","HR","SR","SK","SL","ET","LV","LT","EL","HE","ID","TH","VI","HI","FA","UR",NULL};
    char up[64]; size_t j=0;
    for(size_t i=0;name[i]&&j<sizeof(up)-1;i++) up[j++]=(char)toupper((unsigned char)name[i]);
    up[j]=0;
    /* بادئة مركبة مثل ZH_CN_ أو PT_BR_ */
    if(strlen(up)>=6 && up[2]=='_' && up[5]=='_'){
        char two[3]={up[0],up[1],0};
        for(int i=0;codes[i];i++) if(!strcmp(two,codes[i])){
            _snprintf(buf,cap,"%c%c-%c%c",tolower(up[0]),tolower(up[1]),tolower(up[3]),tolower(up[4]));
            return buf;
        }
    }
    if(strlen(up)>=3 && up[2]=='_'){
        char two[3]={up[0],up[1],0};
        for(int i=0;codes[i];i++) if(!strcmp(two,codes[i])){
            _snprintf(buf,cap,"%c%c",tolower(up[0]),tolower(up[1]));
            return buf;
        }
    }
    _snprintf(buf,cap,"%s","");
    return buf;
}

/* فك كيانات XML الشائعة */
static void xml_unescape_to(Str* o, const unsigned char* s, size_t n){
    size_t i=0;
    while(i<n){
        if(s[i]=='&'){
            if(i+5<=n&&!memcmp(s+i,"&amp;",5)){ str_add(o,"&"); i+=5; continue; }
            if(i+4<=n&&!memcmp(s+i,"&lt;",4)){ str_add(o,"<"); i+=4; continue; }
            if(i+4<=n&&!memcmp(s+i,"&gt;",4)){ str_add(o,">"); i+=4; continue; }
            if(i+6<=n&&!memcmp(s+i,"&quot;",6)){ str_add(o,"\""); i+=6; continue; }
            if(i+6<=n&&!memcmp(s+i,"&apos;",6)){ str_add(o,"'"); i+=6; continue; }
            if(i+3<=n&&s[i+1]=='#'){
                char num[16]; size_t k=0; size_t p=i+2;
                int hex=(p<n&&(s[p]=='x'||s[p]=='X')); if(hex) p++;
                while(p<n&&s[p]!=';'&&k<sizeof(num)-1) num[k++]=(char)s[p++];
                num[k]=0;
                if(p<n&&s[p]==';'&&k>0){
                    long cp=strtol(num,NULL,hex?16:10);
                    if(cp>0&&cp<0x110000){
                        char u[4]; int ul=0;
                        if(cp<0x80) u[ul++]=(char)cp;
                        else if(cp<0x800){ u[ul++]=(char)(0xC0|(cp>>6)); u[ul++]=(char)(0x80|(cp&0x3F)); }
                        else if(cp<0x10000){ u[ul++]=(char)(0xE0|(cp>>12)); u[ul++]=(char)(0x80|((cp>>6)&0x3F)); u[ul++]=(char)(0x80|(cp&0x3F)); }
                        else { u[ul++]=(char)(0xF0|(cp>>18)); u[ul++]=(char)(0x80|((cp>>12)&0x3F)); u[ul++]=(char)(0x80|((cp>>6)&0x3F)); u[ul++]=(char)(0x80|(cp&0x3F)); }
                        str_addn(o,u,ul); i=p+1; continue;
                    }
                }
            }
        }
        str_addn(o,(const char*)s+i,1); i++;
    }
}

/* استخراج مداخل <entry name="KEY">TEXT</entry> و<string name="KEY"> من TextAsset */
static int extract_xml_entries(const unsigned char* text, size_t len,
                               const char* source, const char* ta_name, const char* lang,
                               Str* entries_json){
    int found=0;
    const char* tags[2]={"<entry ","<string "};
    const char* closes[2]={"</entry>","</string>"};
    for(int t=0;t<2;t++){
        size_t taglen=strlen(tags[t]), closelen=strlen(closes[t]);
        size_t pos=0;
        while(pos+taglen<len && found<200000){
            const unsigned char* hit=NULL;
            for(size_t i=pos;i+taglen<=len;i++){
                if(!memcmp(text+i,tags[t],taglen)){ hit=text+i; break; }
            }
            if(!hit) break;
            size_t start=hit-text;
            /* نهاية وسم الفتح */
            size_t gt=start+taglen;
            while(gt<len&&text[gt]!='>') gt++;
            if(gt>=len) break;
            /* خاصية name="..." داخل الوسم */
            const unsigned char* key=NULL; size_t keylen=0;
            for(size_t i=start;i+6<gt;i++){
                if(!memcmp(text+i,"name=\"",6)||!memcmp(text+i,"name='",6)){
                    char q=(char)text[i+5];
                    size_t ks=i+6, ke=ks;
                    while(ke<gt&&text[ke]!=q) ke++;
                    if(ke<gt&&ke>ks){ key=text+ks; keylen=ke-ks; }
                    break;
                }
            }
            if(!key){ pos=gt+1; continue; }
            if(gt>start&&text[gt-1]=='/'){ pos=gt+1; continue; } /* وسم ذاتي الإغلاق */
            /* نص حتى وسم الإغلاق */
            size_t cs=gt+1, ce=cs; int closed=0;
            for(size_t i=cs;i+closelen<=len;i++){
                if(!memcmp(text+i,closes[t],closelen)){ ce=i; closed=1; break; }
            }
            if(!closed) break;
            const unsigned char* val=text+cs; size_t vallen=ce-cs;
            if(vallen>=12&&!memcmp(val,"<![CDATA[",9)&&!memcmp(val+vallen-3,"]]>",3)){
                val+=9; vallen-=12;
            }
            Str un={0}; xml_unescape_to(&un,val,vallen);
            str_addf(entries_json,"%s{\"key\": \"",found?", ":"");
            json_escape_to(entries_json,key,keylen);
            str_add(entries_json,"\", \"text\": \"");
            json_escape_to(entries_json,(const unsigned char*)str_or_empty(&un),un.len);
            str_add(entries_json,"\"}");
            /* صف CSV */
            csv_field_to(&g_csv_rows,key,keylen); str_add(&g_csv_rows,",");
            csv_field_to(&g_csv_rows,(const unsigned char*)lang,strlen(lang)); str_add(&g_csv_rows,",");
            char srcbuf[1024]; _snprintf(srcbuf,sizeof(srcbuf),"%s#%s",source,ta_name);
            csv_field_to(&g_csv_rows,(const unsigned char*)srcbuf,strlen(srcbuf)); str_add(&g_csv_rows,",xml,");
            csv_field_to(&g_csv_rows,(const unsigned char*)str_or_empty(&un),un.len);
            str_add(&g_csv_rows,"\r\n");
            {
                char srcbuf2[1024]; _snprintf(srcbuf2,sizeof(srcbuf2),"%s#%s",source,ta_name);
                int other = lang[0] && strcmp(lang,"en")!=0;
                slim_add(other,key,keylen,lang,srcbuf2,"xml",
                         (const unsigned char*)str_or_empty(&un),un.len);
                if(!other && !g_source_lang[0]) _snprintf(g_source_lang,sizeof(g_source_lang),"en");
            }
            str_free(&un);
            found++;
            pos=ce+closelen;
        }
    }
    return found;
}

static int parse_bundle(Src* src, const char* source, int depth, char* reason, size_t rcap);
static int parse_serialized(Src* src, const char* source, int depth, char* reason, size_t rcap);

/* معالجة TextAsset واحد: نص يُحفظ، ثنائي يُتخطى، حزمة مضمنة تُحلَّل */
static void process_textasset(const unsigned char* obj, size_t obj_len,
                              const char* source, long long path_id, int depth){
    const unsigned char* name; int name_len; size_t next;
    if(!rd_unity_string(obj,obj_len,0,&name,&name_len,&next)){ g_ta_binary++; return; }
    const unsigned char* script; int script_len; size_t next2;
    if(!rd_unity_string(obj,obj_len,next,&script,&script_len,&next2)){ g_ta_binary++; return; }
    char namebuf[256];
    size_t nl=(size_t)name_len<sizeof(namebuf)-1?(size_t)name_len:sizeof(namebuf)-1;
    memcpy(namebuf,name,nl); namebuf[nl]=0;
    if(script_len>=8&&!memcmp(script,"UnityFS\0",8)){
        char sub[1200]; _snprintf(sub,sizeof(sub),"%s#%s",source,namebuf);
        char reason[256]="";
        Src mem={NULL,script,(unsigned long long)script_len};
        int r=parse_bundle(&mem,sub,depth+1,reason,sizeof(reason));
        if(r==1){ g_bundles_parsed++; deep_note(sub,"حزمة مضمنة في TextAsset حُلّلت"); }
        else { g_bundles_skipped++; char st[512]; _snprintf(st,sizeof(st),"حزمة مضمنة لم تُحلَّل (%s) ولم تُرفق خامًا",reason); deep_note(sub,st); }
        return;
    }
    /* نص صالح؟ UTF-8 بلا NUL وبلا بايتات تحكم كثيرة */
    int is_text=script_len>0&&valid_utf8(script,script_len);
    if(is_text){
        int ctrl=0;
        for(int i=0;i<script_len;i++){
            unsigned char c=script[i];
            if(c==0){ is_text=0; break; }
            if(c<0x09||(c>0x0D&&c<0x20)) ctrl++;
        }
        if(ctrl>script_len/100+4) is_text=0;
    }
    if(!is_text){ g_ta_binary++; return; }
    char langbuf[16]; const char* lang=guess_lang(namebuf,langbuf,sizeof(langbuf));
    /* ملف خام داخل الحزمة: textassets/<المصدر>__<الاسم>.txt */
    char srcbase[512]; _snprintf(srcbase,sizeof(srcbase),"%s",source);
    for(char* p=srcbase;*p;p++) if(*p=='/'||*p=='\\'||*p=='#'||*p==':') *p='_';
    char safename[256]; _snprintf(safename,sizeof(safename),"%s",namebuf[0]?namebuf:"unnamed");
    for(char* p=safename;*p;p++) if(*p=='/'||*p=='\\'||*p==':'||*p=='*'||*p=='?'||*p=='"'||*p=='<'||*p=='>'||*p=='|') *p='_';
    char zipname[900];
    _snprintf(zipname,sizeof(zipname),"textassets/%s__%s_%lld.txt",srcbase,safename,path_id);
    Str entries={0};
    int n_entries=extract_xml_entries(script,script_len,source,namebuf,lang,&entries);
    add_memfile(zipname,script,script_len,lang,n_entries>0);
    g_xml_entries+=n_entries;
    char* es=json_escape(source); char* en=json_escape(namebuf);
    str_addf(&g_ta_json,"%s\n    {\"source\": \"%s\", \"name\": \"%s\", \"path_id\": %lld, \"lang\": \"%s\", \"bytes\": %d, \"file\": \"%s\", \"entries\": [%s]}",
             g_ta_json.len?",":"",es,en,path_id,lang,script_len,zipname,str_or_empty(&entries));
    free(es); free(en); str_free(&entries);
    g_ta_kept++;
    g_text_bytes+=script_len;
}

/* ---------- جدول I2 Localization داخل MonoBehaviour ---------- */
static int term_key_ok(const unsigned char* s, int n){
    if(n<2||n>200) return 0;
    int letter=0;
    for(int i=0;i<n;i++){
        unsigned char c=s[i];
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')) letter=1;
        else if((c>='0'&&c<='9')||c=='_'||c=='/'||c=='.'||c=='\''||c=='-'||c==' ') ;
        else return 0;
    }
    if(!letter) return 0;
    if(s[0]==' '||s[n-1]==' ') return 0;
    return 1;
}
/* محاولة قراءة جدول I2 كامل عند موضع عدّاد المصطلحات؛ تُبنى النواتج محليًا
   ولا تُعتمد إلا إذا قُرئت كل المصطلحات بنجاح */
static int i2_try_table(const unsigned char* b, size_t len, size_t count_pos,
                        const char* source, const char* obj_name, long long path_id){
    int count=(int)rd32le(b+count_pos);
    if(count<20||count>200000) return 0;
    size_t pos=count_pos+4;
    Str terms_json={0}, rows={0};
    int lc=-1;
    /* نحتاج أسماء اللغات قبل بناء CSV، لكنها بعد المصطلحات: نخزن المصطلحات
       مؤقتًا في JSON ونبني CSV بعد معرفة اللغات من إعادة قراءة خفيفة */
    typedef struct { size_t key_off; int key_len; size_t* lang_off; int* lang_len; } TermTmp;
    TermTmp* terms=calloc(count,sizeof(TermTmp));
    int ok=1;
    for(int i=0;i<count&&ok;i++){
        const unsigned char* key; int key_len; size_t next;
        if(!rd_unity_string(b,len,pos,&key,&key_len,&next)||!term_key_ok(key,key_len)){ ok=0; break; }
        pos=next;
        if(pos+8>len){ ok=0; break; }
        int typ=(int)rd32le(b+pos); int nlang=(int)rd32le(b+pos+4); pos+=8;
        if(typ<0||typ>16||nlang<1||nlang>64){ ok=0; break; }
        if(lc<0) lc=nlang; else if(nlang!=lc){ ok=0; break; }
        terms[i].key_off=key-b; terms[i].key_len=key_len;
        terms[i].lang_off=malloc(sizeof(size_t)*lc);
        terms[i].lang_len=malloc(sizeof(int)*lc);
        for(int l=0;l<lc;l++){
            const unsigned char* s; int sl;
            if(!rd_unity_string(b,len,pos,&s,&sl,&next)||sl>30000||!valid_utf8(s,sl)){ ok=0; break; }
            terms[i].lang_off[l]=s-b; terms[i].lang_len[l]=sl;
            pos=next;
        }
        if(!ok) break;
        if(pos+4>len){ ok=0; break; }
        int fc=(int)rd32le(b+pos); pos+=4;
        if(fc<0||fc>512){ ok=0; break; }
        pos+=(fc+3)&~3;
        const unsigned char* desc; int desc_len;
        if(pos>len||!rd_unity_string(b,len,pos,&desc,&desc_len,&next)||desc_len>10000){ ok=0; break; }
        pos=next;
        /* JSON للمصطلح */
        str_addf(&terms_json,"%s{\"key\": \"",i?", ":"");
        json_escape_to(&terms_json,key,key_len);
        str_addf(&terms_json,"\", \"type\": %d, \"texts\": [",typ);
        for(int l=0;l<lc;l++){
            str_addf(&terms_json,"%s\"",l?", ":"");
            json_escape_to(&terms_json,b+terms[i].lang_off[l],terms[i].lang_len[l]);
            str_add(&terms_json,"\"");
        }
        str_add(&terms_json,"]}");
    }
    if(!ok){
        for(int i=0;i<count;i++){ free(terms[i].lang_off); free(terms[i].lang_len); }
        free(terms); str_free(&terms_json);
        return 0;
    }
    /* أسماء اللغات بعد المصطلحات: جرّب إزاحات صغيرة حتى يطابق العدد */
    char (*lang_names)[96]=calloc(lc,96);
    char (*lang_codes)[24]=calloc(lc,24);
    for(int l=0;l<lc;l++) _snprintf(lang_names[l],96,"lang%d",l);
    for(size_t delta=0;delta<=24;delta+=4){
        size_t p=pos+delta;
        if(p+4>len) break;
        if((int)rd32le(b+p)!=lc) continue;
        p+=4; int good=1, codes=0;
        char (*tn)[96]=calloc(lc,96); char (*tc)[24]=calloc(lc,24);
        for(int l=0;l<lc&&good;l++){
            const unsigned char* s; int sl; size_t next;
            if(!rd_unity_string(b,len,p,&s,&sl,&next)||sl>80||!valid_utf8(s,sl)){ good=0; break; }
            size_t c=sl<95?(size_t)sl:95; memcpy(tn[l],s,c); tn[l][c]=0; p=next;
            if(!rd_unity_string(b,len,p,&s,&sl,&next)||sl>16){ good=0; break; }
            for(int k=0;k<sl;k++){
                unsigned char ch=s[k];
                if(!((ch>='A'&&ch<='Z')||(ch>='a'&&ch<='z')||ch=='-'||ch=='_')) good=0;
            }
            if(!good) break;
            c=sl<23?(size_t)sl:23; memcpy(tc[l],s,c); tc[l][c]=0; p=next;
            if(sl>0) codes++;
            if(p+4>len){ good=0; break; }
            p+=4; /* flags */
        }
        if(good&&codes>=lc/2){
            memcpy(lang_names,tn,lc*96); memcpy(lang_codes,tc,lc*24);
            free(tn); free(tc);
            break;
        }
        free(tn); free(tc);
    }
    /* CSV: صف لكل مصطلح×لغة غير فارغة */
    char srcbuf[1200]; _snprintf(srcbuf,sizeof(srcbuf),"%s#%s",source,obj_name);
    for(int i=0;i<count;i++){
        for(int l=0;l<lc;l++){
            if(terms[i].lang_len[l]==0) continue;
            const char* lang=lang_codes[l][0]?lang_codes[l]:lang_names[l];
            csv_field_to(&rows,b+terms[i].key_off,terms[i].key_len); str_add(&rows,",");
            csv_field_to(&rows,(const unsigned char*)lang,strlen(lang)); str_add(&rows,",");
            csv_field_to(&rows,(const unsigned char*)srcbuf,strlen(srcbuf)); str_add(&rows,",i2,");
            csv_field_to(&rows,b+terms[i].lang_off[l],terms[i].lang_len[l]);
            str_add(&rows,"\r\n");
        }
    }
    /* نسخة الرفع: عمود لغة المصدر فقط (الإنجليزية إن وُجدت وإلا أول عمود) */
    {
        int src_col=0;
        for(int l=0;l<lc;l++){
            char lowcode[24]; _snprintf(lowcode,sizeof(lowcode),"%s",lang_codes[l]);
            for(char* q=lowcode;*q;q++) *q=(char)tolower((unsigned char)*q);
            if(!strcmp(lowcode,"en")||!strncmp(lowcode,"en-",3)||!_stricmp(lang_names[l],"English")){ src_col=l; break; }
        }
        const char* slang=lang_codes[src_col][0]?lang_codes[src_col]:lang_names[src_col];
        if(!g_source_lang[0]) _snprintf(g_source_lang,sizeof(g_source_lang),"%s",slang);
        for(int i=0;i<count;i++){
            if(terms[i].lang_len[src_col]==0) continue;
            slim_add(0,b+terms[i].key_off,terms[i].key_len,slang,srcbuf,"i2",
                     b+terms[i].lang_off[src_col],terms[i].lang_len[src_col]);
        }
    }
    /* اعتماد الناتج */
    char* es=json_escape(source); char* en=json_escape(obj_name);
    str_addf(&g_i2_json,"%s\n    {\"source\": \"%s\", \"object\": \"%s\", \"path_id\": %lld, \"languages\": [",
             g_i2_json.len?",":"",es,en,path_id);
    free(es); free(en);
    for(int l=0;l<lc;l++){
        char* ln=json_escape(lang_names[l]); char* lc2=json_escape(lang_codes[l]);
        str_addf(&g_i2_json,"%s{\"name\": \"%s\", \"code\": \"%s\"}",l?", ":"",ln,lc2);
        free(ln); free(lc2);
    }
    str_addf(&g_i2_json,"], \"terms\": [%s]}",str_or_empty(&terms_json));
    str_add(&g_csv_rows,str_or_empty(&rows));
    g_i2_tables++; g_i2_terms+=count;
    g_text_bytes+=terms_json.len;
    for(int i=0;i<count;i++){ free(terms[i].lang_off); free(terms[i].lang_len); }
    free(terms); free(lang_names); free(lang_codes);
    str_free(&terms_json); str_free(&rows);
    return 1;
}
static int scan_i2(const unsigned char* b, size_t len,
                   const char* source, const char* obj_name, long long path_id){
    if(len<1024) return 0;
    for(size_t p=28;p+8<len;p+=4){
        int count=(int)rd32le(b+p);
        if(count<20||count>200000) continue;
        /* فحص سريع لأول مصطلح قبل المحاولة الكاملة */
        const unsigned char* key; int key_len; size_t next;
        if(!rd_unity_string(b,len,p+4,&key,&key_len,&next)) continue;
        if(!term_key_ok(key,key_len)) continue;
        if(next+8>len) continue;
        int typ=(int)rd32le(b+next), nlang=(int)rd32le(b+next+4);
        if(typ<0||typ>16||nlang<1||nlang>64) continue;
        if(i2_try_table(b,len,p,source,obj_name,path_id)) return 1;
    }
    return 0;
}

/* ---------- SerializedFile ---------- */
typedef struct { long long path_id; unsigned long long start; unsigned size; int class_id; } UnityObj;
static int parse_serialized(Src* src, const char* source, int depth, char* reason, size_t rcap){
    (void)depth;
    if(src->size<32){ _snprintf(reason,rcap,"ملف أصغر من ترويسة Unity"); return 0; }
    unsigned char hdr[64];
    if(!src_read(src,0,hdr,48)){ _snprintf(reason,rcap,"تعذرت قراءة الترويسة"); return 0; }
    unsigned version=rd32be(hdr+8);
    if(version<14||version>22){
        _snprintf(reason,rcap,"ليس ملف Unity SerializedFile معروفًا (إصدار ترويسة %u)",version);
        return 0;
    }
    unsigned long long metadata_size, file_size, data_offset;
    size_t meta_start;
    if(version>=22){
        metadata_size=rd64be(hdr+16); file_size=rd64be(hdr+24); data_offset=rd64be(hdr+32);
        meta_start=48;
        if(hdr[40]!=0){ _snprintf(reason,rcap,"ترتيب بايتات كبير غير مدعوم"); return 0; }
    }else if(version>=14){
        metadata_size=rd32be(hdr+0); file_size=rd32be(hdr+4); data_offset=rd32be(hdr+12);
        meta_start=20;
        if(hdr[16]!=0){ _snprintf(reason,rcap,"ترتيب بايتات كبير غير مدعوم"); return 0; }
    }else{
        _snprintf(reason,rcap,"إصدار SerializedFile غير مدعوم (v%u)",version);
        return 0;
    }
    if(file_size>src->size||data_offset>src->size||metadata_size>128ull*1024*1024||
       meta_start+metadata_size>src->size){
        _snprintf(reason,rcap,"أحجام ترويسة غير منطقية");
        return 0;
    }
    size_t meta_len=(size_t)(meta_start+metadata_size);
    unsigned char* meta=src_read_mem(src,0,meta_len);
    if(!meta){ _snprintf(reason,rcap,"تعذرت قراءة بيانات الوصف"); return 0; }
    size_t pos=meta_start;
    /* إصدار Unity نصًا منتهيًا بصفر */
    size_t vend=pos;
    while(vend<meta_len&&meta[vend]) vend++;
    if(vend>=meta_len||vend-pos>32){ free(meta); _snprintf(reason,rcap,"إصدار Unity غير مقروء"); return 0; }
    char uver[40]; size_t ul=vend-pos<sizeof(uver)-1?vend-pos:sizeof(uver)-1;
    memcpy(uver,meta+pos,ul); uver[ul]=0;
    pos=vend+1;
    if(pos+5>meta_len){ free(meta); _snprintf(reason,rcap,"بيانات وصف ناقصة"); return 0; }
    pos+=4; /* المنصة */
    int typetree=meta[pos++];
    if(typetree){ free(meta); _snprintf(reason,rcap,"TypeTree مفعّل في هذا الملف (Unity %s)",uver); return 0; }
    if(pos+4>meta_len){ free(meta); _snprintf(reason,rcap,"بيانات وصف ناقصة"); return 0; }
    int type_count=(int)rd32le(meta+pos); pos+=4;
    if(type_count<0||type_count>200000){ free(meta); _snprintf(reason,rcap,"عدد أنواع غير منطقي"); return 0; }
    int* class_ids=malloc(sizeof(int)*(type_count? type_count:1));
    int ok=1;
    for(int i=0;i<type_count&&ok;i++){
        if(pos+4>meta_len){ ok=0; break; }
        int cid=(int)rd32le(meta+pos); pos+=4;
        class_ids[i]=cid;
        if(version>=16) pos+=1;              /* isStripped */
        if(version>=17) pos+=2;              /* scriptTypeIndex */
        if(version>=13){
            if(cid==114) pos+=16;            /* بصمة السكربت */
            pos+=16;                         /* بصمة النوع */
        }
        if(pos>meta_len) ok=0;
    }
    if(!ok||pos+4>meta_len){ free(meta); free(class_ids); _snprintf(reason,rcap,"جدول أنواع تالف"); return 0; }
    int obj_count=(int)rd32le(meta+pos); pos+=4;
    if(obj_count<0||obj_count>5000000){ free(meta); free(class_ids); _snprintf(reason,rcap,"عدد كائنات غير منطقي"); return 0; }
    UnityObj* objs=malloc(sizeof(UnityObj)*(obj_count?obj_count:1));
    for(int i=0;i<obj_count&&ok;i++){
        pos=(pos+3)&~(size_t)3;
        size_t need=8+(version>=22?8:4)+4+4;
        if(pos+need>meta_len){ ok=0; break; }
        objs[i].path_id=(long long)rd64le(meta+pos); pos+=8;
        if(version>=22){ objs[i].start=rd64le(meta+pos); pos+=8; }
        else { objs[i].start=rd32le(meta+pos); pos+=4; }
        objs[i].size=rd32le(meta+pos); pos+=4;
        int tid=(int)rd32le(meta+pos); pos+=4;
        if(tid<0||tid>=type_count){ ok=0; break; }
        objs[i].class_id=class_ids[tid];
        if(data_offset+objs[i].start+objs[i].size>src->size){ ok=0; break; }
    }
    free(meta); free(class_ids);
    if(!ok){ free(objs); _snprintf(reason,rcap,"جدول كائنات تالف أو خارج حدود الملف"); return 0; }
    int ta=0, mb=0;
    for(int i=0;i<obj_count;i++){
        if(objs[i].class_id==49){
            ta++;
            if(objs[i].size>96u*1024*1024){ g_ta_binary++; continue; }
            unsigned char* obj=src_read_mem(src,data_offset+objs[i].start,objs[i].size);
            if(obj){ process_textasset(obj,objs[i].size,source,objs[i].path_id,depth); free(obj); }
        }else if(objs[i].class_id==114){
            mb++;
            if(objs[i].size<1024||objs[i].size>64u*1024*1024) continue;
            unsigned char* obj=src_read_mem(src,data_offset+objs[i].start,objs[i].size);
            if(!obj) continue;
            char obj_name[128]="";
            const unsigned char* nm; int nm_len; size_t nx;
            if(rd_unity_string(obj,objs[i].size,28,&nm,&nm_len,&nx)&&nm_len<120&&valid_utf8(nm,nm_len)){
                memcpy(obj_name,nm,nm_len); obj_name[nm_len]=0;
            }
            scan_i2(obj,objs[i].size,source,obj_name,objs[i].path_id);
            free(obj);
        }
    }
    free(objs);
    char st[256];
    _snprintf(st,sizeof(st),"حُلّل (Unity %s، %d كائن، %d TextAsset، %d MonoBehaviour)",uver,obj_count,ta,mb);
    deep_note(source,st);
    return 1;
}

/* ---------- AssetBundle (UnityFS) ---------- */
static unsigned char* lz4_block_decompress(const unsigned char* in, size_t in_len, size_t out_len){
    unsigned char* out=malloc(out_len?out_len:1);
    if(!out) return NULL;
    size_t ip=0, op=0;
    while(ip<in_len){
        unsigned token=in[ip++];
        size_t litlen=token>>4;
        if(litlen==15){
            unsigned b;
            do{ if(ip>=in_len){ free(out); return NULL; } b=in[ip++]; litlen+=b; }while(b==255);
        }
        if(ip+litlen>in_len||op+litlen>out_len){ free(out); return NULL; }
        memcpy(out+op,in+ip,litlen); ip+=litlen; op+=litlen;
        if(ip>=in_len) break;
        if(ip+2>in_len){ free(out); return NULL; }
        size_t offset=in[ip]|(in[ip+1]<<8); ip+=2;
        if(offset==0||offset>op){ free(out); return NULL; }
        size_t matchlen=token&0xF;
        if(matchlen==15){
            unsigned b;
            do{ if(ip>=in_len){ free(out); return NULL; } b=in[ip++]; matchlen+=b; }while(b==255);
        }
        matchlen+=4;
        if(op+matchlen>out_len){ free(out); return NULL; }
        for(size_t k=0;k<matchlen;k++){ out[op]=out[op-offset]; op++; }
    }
    if(op!=out_len){ free(out); return NULL; }
    return out;
}
static int bundle_cstr(Src* src, unsigned long long* pos, char* buf, size_t cap){
    size_t j=0;
    while(*pos<src->size){
        unsigned char c;
        if(!src_read(src,*pos,&c,1)) return 0;
        (*pos)++;
        if(c==0){ buf[j]=0; return 1; }
        if(j+1<cap) buf[j++]=(char)c;
        if(j>256) return 0;
    }
    return 0;
}
/* يعيد 1 إن حُلّلت، 0 إن تعذر (والسبب في reason) */
static int parse_bundle(Src* src, const char* source, int depth, char* reason, size_t rcap){
    if(depth>3){ _snprintf(reason,rcap,"تداخل حزم عميق"); return 0; }
    unsigned long long pos=0;
    char sig[32], uver[64], urev[64];
    if(!bundle_cstr(src,&pos,sig,sizeof(sig))||strcmp(sig,"UnityFS")){
        _snprintf(reason,rcap,"ليست حزمة UnityFS");
        return 0;
    }
    unsigned char tmp[8];
    if(!src_read(src,pos,tmp,4)){ _snprintf(reason,rcap,"ترويسة حزمة ناقصة"); return 0; }
    pos+=4; /* إصدار الحزمة */
    if(!bundle_cstr(src,&pos,uver,sizeof(uver))||!bundle_cstr(src,&pos,urev,sizeof(urev))){
        _snprintf(reason,rcap,"ترويسة حزمة ناقصة"); return 0;
    }
    if(pos+20>src->size){ _snprintf(reason,rcap,"ترويسة حزمة ناقصة"); return 0; }
    unsigned char hdr[20];
    src_read(src,pos,hdr,20); pos+=20;
    unsigned comp_blocks=rd32be(hdr+8), uncomp_blocks=rd32be(hdr+12), flags=rd32be(hdr+16);
    unsigned comp_type=flags&0x3F;
    if(comp_blocks>64u*1024*1024||uncomp_blocks>64u*1024*1024){
        _snprintf(reason,rcap,"معلومات كتل ضخمة غير منطقية"); return 0;
    }
    unsigned long long blocks_at = (flags&0x80)? src->size-comp_blocks : pos;
    unsigned char* bi_raw=src_read_mem(src,blocks_at,comp_blocks);
    if(!bi_raw){ _snprintf(reason,rcap,"تعذرت قراءة معلومات الكتل"); return 0; }
    unsigned char* bi=NULL;
    if(comp_type==0){ bi=bi_raw; }
    else if(comp_type==2||comp_type==3){
        bi=lz4_block_decompress(bi_raw,comp_blocks,uncomp_blocks);
        free(bi_raw);
        if(!bi){ _snprintf(reason,rcap,"فشل فك LZ4 لمعلومات الكتل"); return 0; }
    }else{
        free(bi_raw);
        _snprintf(reason,rcap,"ضغط معلومات كتل غير مدعوم (%u)",comp_type);
        return 0;
    }
    size_t bp=16; /* بصمة */
    if(bp+4>uncomp_blocks){ free(bi); _snprintf(reason,rcap,"معلومات كتل تالفة"); return 0; }
    int nblocks=(int)rd32be(bi+bp); bp+=4;
    if(nblocks<0||nblocks>100000){ free(bi); _snprintf(reason,rcap,"عدد كتل غير منطقي"); return 0; }
    typedef struct { unsigned uncomp, comp, flags; } Block;
    Block* blocks=malloc(sizeof(Block)*(nblocks?nblocks:1));
    unsigned long long total_uncomp=0;
    int ok=1;
    for(int i=0;i<nblocks&&ok;i++){
        if(bp+10>uncomp_blocks){ ok=0; break; }
        blocks[i].uncomp=rd32be(bi+bp); blocks[i].comp=rd32be(bi+bp+4);
        blocks[i].flags=(bi[bp+8]<<8)|bi[bp+9]; bp+=10;
        total_uncomp+=blocks[i].uncomp;
    }
    if(!ok||bp+4>uncomp_blocks){ free(bi); free(blocks); _snprintf(reason,rcap,"معلومات كتل تالفة"); return 0; }
    int nnodes=(int)rd32be(bi+bp); bp+=4;
    if(nnodes<0||nnodes>100000){ free(bi); free(blocks); _snprintf(reason,rcap,"عدد ملفات حزمة غير منطقي"); return 0; }
    typedef struct { unsigned long long off, size; unsigned flags; char path[256]; } Node;
    Node* nodes=malloc(sizeof(Node)*(nnodes?nnodes:1));
    for(int i=0;i<nnodes&&ok;i++){
        if(bp+20>uncomp_blocks){ ok=0; break; }
        nodes[i].off=rd64be(bi+bp); nodes[i].size=rd64be(bi+bp+8);
        nodes[i].flags=rd32be(bi+bp+16); bp+=20;
        size_t j=0;
        while(bp<uncomp_blocks&&bi[bp]){
            if(j<sizeof(nodes[i].path)-1) nodes[i].path[j++]=(char)bi[bp];
            bp++;
        }
        nodes[i].path[j]=0;
        if(bp>=uncomp_blocks){ ok=0; break; }
        bp++; /* صفر النهاية */
    }
    free(bi);
    if(!ok){ free(blocks); free(nodes); _snprintf(reason,rcap,"دليل حزمة تالف"); return 0; }
    if(total_uncomp>512ull*1024*1024){
        free(blocks); free(nodes);
        _snprintf(reason,rcap,"حزمة ضخمة بعد الفك (%llu ميجا)",total_uncomp/1048576);
        return 0;
    }
    /* فك الكتل: LZ4 مدعوم، LZMA لا (يُبلَّغ ويُتخطى أو يعود خامًا) */
    unsigned char* data=malloc(total_uncomp? (size_t)total_uncomp:1);
    unsigned long long src_pos = (flags&0x80)? pos : pos+comp_blocks;
    unsigned long long out_pos=0;
    for(int i=0;i<nblocks&&ok;i++){
        unsigned bc=blocks[i].flags&0x3F;
        if(bc==0){
            if(!src_read(src,src_pos,data+out_pos,blocks[i].comp)||blocks[i].comp!=blocks[i].uncomp) ok=0;
        }else if(bc==2||bc==3){
            unsigned char* chunk=src_read_mem(src,src_pos,blocks[i].comp);
            if(!chunk){ ok=0; break; }
            unsigned char* dec=lz4_block_decompress(chunk,blocks[i].comp,blocks[i].uncomp);
            free(chunk);
            if(!dec){ ok=0; break; }
            memcpy(data+out_pos,dec,blocks[i].uncomp); free(dec);
        }else if(bc==1){
            _snprintf(reason,rcap,"كتل الحزمة مضغوطة LZMA (غير مدعومة بعد)");
            free(data); free(blocks); free(nodes);
            return 0;
        }else{
            _snprintf(reason,rcap,"ضغط كتل غير معروف (%u)",bc);
            free(data); free(blocks); free(nodes);
            return 0;
        }
        src_pos+=blocks[i].comp;
        out_pos+=blocks[i].uncomp;
    }
    free(blocks);
    if(!ok){ free(data); free(nodes); _snprintf(reason,rcap,"فشل فك كتل الحزمة"); return 0; }
    int inner_ok=0;
    for(int i=0;i<nnodes;i++){
        const char* p=nodes[i].path;
        size_t pl=strlen(p);
        if((pl>5&&!strcmp(p+pl-5,".resS"))||(pl>9&&!strcmp(p+pl-9,".resource"))) continue;
        if(nodes[i].off+nodes[i].size>total_uncomp) continue;
        char sub[1400]; _snprintf(sub,sizeof(sub),"%s#%s",source,p);
        Src mem={NULL,data+nodes[i].off,nodes[i].size};
        char r2[256]="";
        if(parse_serialized(&mem,sub,depth+1,r2,sizeof(r2))) inner_ok++;
        else deep_note(sub,r2);
    }
    free(data); free(nodes);
    if(!inner_ok){ _snprintf(reason,rcap,"لا ملف Serialized قابل للتحليل داخل الحزمة"); return 0; }
    return 1;
}

/* تحليل ملف عميق واحد من القرص؛ يعيد 1 محللًا، 0 متعذرًا (سبب في reason)،
   ويضبط *is_bundle */
static int analyze_deep_file(const wchar_t* full, const char* source,
                             int* is_bundle, char* reason, size_t rcap){
    FILE* f=_wfopen(full,L"rb");
    if(!f){ _snprintf(reason,rcap,"تعذر فتح الملف"); *is_bundle=0; return 0; }
    _fseeki64(f,0,SEEK_END);
    long long sz=_ftelli64(f);
    Src src={f,NULL,(unsigned long long)sz};
    unsigned char sig[8]={0};
    src_read(&src,0,sig,8);
    *is_bundle=!memcmp(sig,"UnityFS\0",8);
    int r;
    if(*is_bundle) r=parse_bundle(&src,source,0,reason,rcap);
    else r=parse_serialized(&src,source,0,reason,rcap);
    fclose(f);
    return r;
}

static int cmp_entry(const void* a, const void* b){
    Entry* ea=*(Entry**)a; Entry* eb=*(Entry**)b;
    if(ea->priority!=eb->priority) return ea->priority-eb->priority;
    if(ea->size<eb->size) return -1;
    if(ea->size>eb->size) return 1;
    return 0;
}

/* ---------- الاستخراج ---------- */
typedef struct {
    wchar_t out_path[MAX_PATH*2];
    wchar_t out_folder[MAX_PATH*2];
    int parts; int files_included; int files_excluded_big;
    unsigned long long bytes_included;
    char engine[64];
    int total_files;
    char mode[16];            /* smart / raw / surface */
    int i2_terms, textassets, xml_entries, skipped_bundles;
    char fallback_reason[512];
    /* حزمة الرفع النحيفة v5 */
    char game_name[256];
    int upload_ready, upload_files, upload_text_count, excluded_raw;
    unsigned long long upload_bytes, upload_uncompressed, slim_bytes, all_lang_bytes;
    wchar_t upload_zip[MAX_PATH*2];
    wchar_t upload_manifest[MAX_PATH*2];
    char upload_reason[512];
    char upload_file_list[4096];
} ExtractResult;
static void build_upload_package(const wchar_t* game_dir,const wchar_t* base,
                                 const char* base_u8,const char* engine,
                                 const char* mode,int smart,
                                 Entry** cand,int nc,int n_raw,
                                 ExtractResult* res);

static int ensure_dir(const wchar_t* path){
    if(!path || !path[0]) return 0;
    wchar_t tmp[MAX_PATH*2];
    _snwprintf(tmp,MAX_PATH*2,L"%s",path);
    size_t len=wcslen(tmp);
    while(len>3 && tmp[len-1]==L'\\') tmp[--len]=0;
    for(wchar_t* p=tmp+3;*p;p++){
        if(*p==L'\\'){
            *p=0;
            if(!CreateDirectoryW(tmp,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return 0;
            *p=L'\\';
        }
    }
    if(!CreateDirectoryW(tmp,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return 0;
    DWORD attr=GetFileAttributesW(tmp);
    return attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY);
}
static void sanitize_name(const wchar_t* in, wchar_t* out, size_t cap){
    size_t j=0;
    for(size_t i=0;in[i] && j+1<cap;i++){
        wchar_t c=in[i];
        if(c==L'<'||c==L'>'||c==L':'||c==L'"'||c==L'/'||c==L'\\'||
           c==L'|'||c==L'?'||c==L'*'||c<32) c=L'-';
        out[j++]=c;
    }
    while(j>0 && (out[j-1]==L' '||out[j-1]==L'.')) j--;
    out[j]=0;
    if(!out[0]) _snwprintf(out,cap,L"Game");
}

/* قائمة عناصر الإخراج النامية */
typedef struct { Item* v; int n, cap; } Items;
static void items_push(Items* it, Item item){
    if(it->n>=it->cap){ it->cap=it->cap?it->cap*2:64; it->v=realloc(it->v,it->cap*sizeof(Item)); }
    it->v[it->n++]=item;
}
static void items_push_file(Items* it, Entry* e){
    unsigned long long sz=e->size;
    int chunks = sz>CHUNK_BYTES ? (int)((sz+CHUNK_BYTES-1)/CHUNK_BYTES) : 1;
    char* rel=wu8(e->rel);
    for(char* q=rel;*q;q++) if(*q=='\\') *q='/';
    for(int c=0;c<chunks;c++){
        Item item; memset(&item,0,sizeof(item));
        char name[MAX_PATH*2+32];
        if(chunks>1) _snprintf(name,sizeof(name),"%s.chunk%03d",rel,c+1);
        else _snprintf(name,sizeof(name),"%s",rel);
        item.name=strdup(name);
        item.e=e;
        item.offset=(unsigned long long)c*CHUNK_BYTES;
        item.length=sz-item.offset>CHUNK_BYTES?CHUNK_BYTES:sz-item.offset;
        item.chunk_idx=c+1; item.chunk_count=chunks;
        items_push(it,item);
    }
    free(rel);
}
static void items_push_mem(Items* it, const char* name, char* data, size_t len, int owned){
    Item item; memset(&item,0,sizeof(item));
    item.name=strdup(name);
    item.mem=data; item.mem_len=len; item.length=len; item.mem_owned=owned;
    item.chunk_idx=1; item.chunk_count=1;
    items_push(it,item);
}

/* out_parent مكان الحفظ؛ يُنشأ داخله مجلد واحد Arabha-Extract-<اللعبة>.
   الوضع الذكي افتراضي: نصوص فقط. force_raw يعيد سلوك النسخة 3 الخام. */
static int do_extract(const wchar_t* game_dir, const wchar_t* out_parent,
                      int force_raw, ExtractResult* res){
    memset(res,0,sizeof(*res));
    collector_reset();
    g_count=0; g_total_size=0;
    walk(game_dir,L"",0);
    res->total_files=g_count;
    const char* engine=detect_engine();
    strncpy(res->engine,engine,sizeof(res->engine)-1);
    for(int i=0;i<g_count;i++) classify(&g_entries[i]);

    Entry** cand=malloc(sizeof(Entry*)*(g_count+1));
    int nc=0, excluded_big=0, deep_files=0;
    for(int i=0;i<g_count;i++){
        if(g_entries[i].candidate){ cand[nc++]=&g_entries[i]; if(g_entries[i].deep) deep_files++; }
        else if(g_entries[i].size>MAX_FILE_BYTES) excluded_big++;
    }
    res->files_excluded_big=excluded_big;
    qsort(cand,nc,sizeof(Entry*),cmp_entry);

    /* اسم اللعبة ومجلد الناتج */
    wchar_t game_trim[MAX_PATH*2];
    _snwprintf(game_trim,MAX_PATH*2,L"%s",game_dir);
    size_t gt_len=wcslen(game_trim);
    while(gt_len>3 && game_trim[gt_len-1]==L'\\') game_trim[--gt_len]=0;
    const wchar_t* raw_base=wcsrchr(game_trim,L'\\');
    raw_base=raw_base?raw_base+1:game_trim;
    wchar_t base_buf[MAX_PATH];
    sanitize_name(raw_base,base_buf,MAX_PATH);
    const wchar_t* base=base_buf;
    char* base_u8=wu8(raw_base);
    char* dir_u8=wu8(game_dir);
    if(!ensure_dir(out_parent)){
        free(cand); free(base_u8); free(dir_u8);
        for(int i=0;i<g_count;i++) free(g_entries[i].rel);
        g_count=0; collector_reset();
        return 0;
    }
    _snwprintf(res->out_folder,MAX_PATH*2,L"%s\\Arabha-Extract-%s",out_parent,base);
    int folder_suffix=2;
    while(GetFileAttributesW(res->out_folder)!=INVALID_FILE_ATTRIBUTES){
        _snwprintf(res->out_folder,MAX_PATH*2,L"%s\\Arabha-Extract-%s-%d",
                   out_parent,base,folder_suffix++);
    }
    if(!ensure_dir(res->out_folder)){
        free(cand); free(base_u8); free(dir_u8);
        for(int i=0;i<g_count;i++) free(g_entries[i].rel);
        g_count=0; collector_reset();
        return 0;
    }
    char* out_folder_u8=wu8(res->out_folder);

    /* التحليل الذكي للملفات العميقة */
    Entry** raw_include=malloc(sizeof(Entry*)*(nc+1)); int n_raw=0;
    Entry** skipped_bundles=malloc(sizeof(Entry*)*(nc+1)); int n_skipped=0;
    int smart=0;
    char first_reason[256]="";
    if(!force_raw && deep_files>0){
        for(int i=0;i<nc;i++){
            if(!cand[i]->deep) continue;
            wchar_t full[MAX_PATH*2];
            _snwprintf(full,MAX_PATH*2,L"%s\\%s",game_dir,cand[i]->rel);
            char* rel=wu8(cand[i]->rel);
            for(char* q=rel;*q;q++) if(*q=='\\') *q='/';
            int is_bundle=0; char reason[256]="";
            int r=analyze_deep_file(full,rel,&is_bundle,reason,sizeof(reason));
            if(r){
                if(is_bundle){ g_bundles_parsed++; deep_note(rel,"حزمة حُلّلت"); }
                else g_ser_parsed++;
            }else{
                if(!first_reason[0]) _snprintf(first_reason,sizeof(first_reason),"%s: %s",rel,reason);
                if(is_bundle){
                    skipped_bundles[n_skipped++]=cand[i];
                    char st[512];
                    _snprintf(st,sizeof(st),"حزمة لم تُحلَّل (%s)",reason);
                    deep_note(rel,st);
                }else{
                    g_ser_failed++;
                    raw_include[n_raw++]=cand[i];
                    char st[512];
                    _snprintf(st,sizeof(st),"لم يُحلَّل (%s) — أُرفق خامًا",reason);
                    deep_note(rel,st);
                }
            }
            free(rel);
        }
        smart = (g_i2_terms>0 || g_ta_kept>0);
        if(!smart){
            _snprintf(res->fallback_reason,sizeof(res->fallback_reason),
                      "لم يُعثر على نصوص قابلة للاستخراج الذكي في الملفات العميقة%s%s — أُرفقت خامًا كما في النسخة 3",
                      first_reason[0]?" (أول سبب: ":"",first_reason[0]?first_reason:"");
            if(first_reason[0]) strncat(res->fallback_reason,")",sizeof(res->fallback_reason)-strlen(res->fallback_reason)-1);
        }
    }else if(force_raw){
        _snprintf(res->fallback_reason,sizeof(res->fallback_reason),"استخراج خام بطلب المستخدم");
    }
    /* حزم متخطاة بلا أي دليل توطين آخر: أرفقها خامًا حتى لا تضيع نصوصها */
    int bundles_raw=0;
    if(smart && n_skipped>0 && g_i2_terms==0 && g_xml_entries==0){
        bundles_raw=1;
        for(int i=0;i<n_skipped;i++) raw_include[n_raw++]=skipped_bundles[i];
    }
    const char* mode = smart?"smart":(deep_files>0?"raw":"surface");
    strncpy(res->mode,mode,sizeof(res->mode)-1);
    res->i2_terms=g_i2_terms; res->textassets=g_ta_kept;
    res->xml_entries=g_xml_entries;
    res->skipped_bundles=smart&&!bundles_raw?n_skipped:0;

    /* بناء عناصر الإخراج */
    Items items={0};
    Str texts_json={0}, texts_csv={0};
    int surface_files=0;
    if(smart){
        char* eb=json_escape(base_u8);
        str_addf(&texts_json,"{\n  \"extractor\": \"arabha-extractor-6.7\",\n  \"game\": \"%s\",\n  \"mode\": \"smart\",\n  \"i2_tables\": [%s\n  ],\n  \"text_assets\": [%s\n  ]\n}\n",
                 eb,str_or_empty(&g_i2_json),str_or_empty(&g_ta_json));
        free(eb);
        str_add(&texts_csv,"key,lang,source,kind,text\r\n");
        str_add(&texts_csv,str_or_empty(&g_csv_rows));
        items_push_mem(&items,"texts.json",texts_json.buf,texts_json.len,0);
        items_push_mem(&items,"texts.csv",texts_csv.buf,texts_csv.len,0);
        for(int i=0;i<g_nmem;i++)
            items_push_mem(&items,g_memfiles[i].name,g_memfiles[i].data,g_memfiles[i].len,0);
        for(int i=0;i<nc;i++) if(!cand[i]->deep){ items_push_file(&items,cand[i]); surface_files++; }
        for(int i=0;i<n_raw;i++) items_push_file(&items,raw_include[i]);
    }else{
        for(int i=0;i<nc;i++){ items_push_file(&items,cand[i]); if(!cand[i]->deep) surface_files++; }
    }

    /* تقسيم لأجزاء ZIP */
    int parts=1; unsigned long long acc=0;
    for(int i=0;i<items.n;i++){
        if(acc+items.v[i].length>PART_CAP_BYTES && acc>0){ parts++; acc=0; }
        acc+=items.v[i].length;
    }
    res->parts=parts;
    unsigned long long bytes=0;
    for(int i=0;i<items.n;i++) bytes+=items.v[i].length;
    res->bytes_included=bytes;
    res->files_included=nc;

    /* التقرير */
    Str txt={0}, js={0};
    const char* mode_ar = smart?"ذكي (نصوص فقط)":(deep_files>0?"خام (ملفات الأصول كاملة)":"سطحي (لا ملفات Unity عميقة)");
    str_addf(&txt,"تقرير مستخرج عرّبها 5\r\nاللعبة: %s\r\nالمجلد: %s\r\nمجلد الناتج: %s\r\nالمحرك: %s\r\nالوضع: %s\r\n",
             base_u8,dir_u8,out_folder_u8,engine,mode_ar);
    if(res->fallback_reason[0]&&!smart)
        str_addf(&txt,"سبب الرجوع للخام: %s\r\n",res->fallback_reason);
    str_addf(&txt,"إجمالي الملفات المجرودة: %d\r\nملفات مرشحة: %d (منها %d ملف Unity عميق)\r\nأجزاء ZIP داخل مجلد الناتج: %d\r\nحجم الناتج قبل الضغط: %llu بايت\r\n",
             g_count,nc,deep_files,parts,bytes);
    if(smart){
        str_addf(&txt,"مصطلحات I2: %d في %d جدول\r\nTextAssets نصية: %d (ثنائية متخطاة: %d) ومداخل XML: %d\r\nملفات سطحية مرفقة: %d\r\n",
                 g_i2_terms,g_i2_tables,g_ta_kept,g_ta_binary,g_xml_entries,surface_files);
        if(n_raw>0)
            str_addf(&txt,"ملفات عميقة أُرفقت خامًا لتعذر تحليلها%s: %d\r\n",
                     bundles_raw?" (منها حزم لم تُحلَّل وبلا دليل توطين آخر)":"",n_raw);
        if(res->skipped_bundles>0)
            str_addf(&txt,"حزم لم تُحلَّل ولم تُرفق خامًا لأن النصوص وُجدت في الملفات الرئيسية: %d (تفاصيلها أدناه؛ إن احتجتها فعّل «استخراج خام كامل»)\r\n",
                     res->skipped_bundles);
        str_add(&txt,"النصوص في texts.json وtexts.csv وملفات textassets/ داخل ZIP.\r\n");
    }
    str_add(&txt,"لم يُعدَّل أي ملف في اللعبة. الصور والصوت (.resS/.resource) وملفات chroma وmanifest وMonoBleedingEdge مستبعدة.\r\n");
    if(!smart)
        str_add(&txt,"الملف الكبير المقسم قطعًا (.chunk001 ثم .chunk002...) يُعاد تجميعه بلصق القطع بترتيبها الرقمي.\r\n");
    if(g_deep_notes_txt.len)
        str_addf(&txt,"\r\nتحليل الملفات العميقة:\r\n%s",g_deep_notes_txt.buf);
    str_add(&txt,"\r\nالملفات المرشحة:\r\n");
    char* esc_dir=json_escape(dir_u8); char* esc_base=json_escape(base_u8);
    char* esc_out=json_escape(out_folder_u8); char* esc_reason=json_escape(res->fallback_reason);
    str_addf(&js,"{\n  \"extractor\": \"arabha-extractor-6.7\",\n  \"game\": \"%s\",\n  \"folder\": \"%s\",\n  \"output_folder\": \"%s\",\n  \"engine\": \"%s\",\n  \"mode\": \"%s\",\n  \"fallback_reason\": \"%s\",\n  \"total_files\": %d,\n  \"candidate_files\": %d,\n  \"deep_files\": %d,\n  \"parts\": %d,\n  \"output_bytes\": %llu,\n  \"i2_tables\": %d,\n  \"i2_terms\": %d,\n  \"text_assets\": %d,\n  \"text_assets_binary\": %d,\n  \"xml_entries\": %d,\n  \"bundles_parsed\": %d,\n  \"bundles_skipped\": %d,\n  \"deep_analysis\": [%s\n  ],\n  \"files\": [",
             esc_base,esc_dir,esc_out,engine,mode,esc_reason,g_count,nc,deep_files,parts,bytes,
             g_i2_tables,g_i2_terms,g_ta_kept,g_ta_binary,g_xml_entries,
             g_bundles_parsed,res->skipped_bundles,str_or_empty(&g_deep_notes_json));
    for(int i=0;i<nc;i++){
        char* rel=wu8(cand[i]->rel);
        int chunks = cand[i]->size>CHUNK_BYTES ? (int)((cand[i]->size+CHUNK_BYTES-1)/CHUNK_BYTES) : 1;
        str_addf(&txt,"- %s (%llu بايت%s%s)\r\n",rel,cand[i]->size,
                 cand[i]->deep?"، عميق":"",chunks>1?"، مقسم قطعًا":"");
        char* er=json_escape(rel);
        str_addf(&js,"%s\n    {\"path\": \"%s\", \"size\": %llu, \"priority\": %d, \"deep\": %s, \"chunks\": %d}",
                 i?",":"",er,cand[i]->size,cand[i]->priority,cand[i]->deep?"true":"false",chunks);
        free(rel); free(er);
    }
    str_add(&js,"\n  ]\n}\n");

    /* كتابة الأجزاء */
    int idx=0, ok=1;
    for(int part=1;part<=parts;part++){
        int start=idx; unsigned long long a=0;
        while(idx<items.n && (a+items.v[idx].length<=PART_CAP_BYTES || a==0)){
            a+=items.v[idx].length; idx++;
        }
        wchar_t zip_path[MAX_PATH*2];
        if(parts==1)
            _snwprintf(zip_path,MAX_PATH*2,L"%s\\Arabha-Extract-%s.zip",res->out_folder,base);
        else
            _snwprintf(zip_path,MAX_PATH*2,L"%s\\Arabha-Extract-%s-part%d.zip",res->out_folder,base,part);
        int suffix=2;
        while(GetFileAttributesW(zip_path)!=INVALID_FILE_ATTRIBUTES){
            if(parts==1)
                _snwprintf(zip_path,MAX_PATH*2,L"%s\\Arabha-Extract-%s-%d.zip",res->out_folder,base,suffix++);
            else
                _snwprintf(zip_path,MAX_PATH*2,L"%s\\Arabha-Extract-%s-part%d-%d.zip",res->out_folder,base,part,suffix++);
        }
        if(part==1) wcscpy(res->out_path,zip_path);
        if(!zip_write(zip_path,game_dir,items.v+start,idx-start,txt.buf,js.buf)) ok=0;
    }
    build_upload_package(game_dir,base,base_u8,engine,mode,smart,cand,nc,n_raw,res);
    for(int i=0;i<items.n;i++){ free(items.v[i].name); if(items.v[i].mem_owned) free(items.v[i].mem); }
    free(items.v);
    str_free(&texts_json); str_free(&texts_csv);
    free(raw_include); free(skipped_bundles);
    free(cand); free(base_u8); free(dir_u8); free(out_folder_u8);
    free(esc_dir); free(esc_base); free(esc_out); free(esc_reason);
    str_free(&txt); str_free(&js);
    for(int i=0;i<g_count;i++) free(g_entries[i].rel);
    g_count=0;
    collector_reset();
    return ok;
}


/* ---------- حزمة الرفع النحيفة والرفع الاختياري (v5) ----------
   حزمة الرفع منفصلة عن ZIP المحلي الكامل: لغة المصدر فقط، بلا مكرر،
   بلا textassets خام مكررة مع مداخلها، بلا ملفات خام/تنفيذية، مضغوطة
   في ZIP واحد بحد 10MB. لا رفع إلا بمعاينة وموافقة صريحة. */
#define UPLOAD_MAX_COMPRESSED (10u*1024u*1024u)
#define UPLOAD_MAX_UNCOMPRESSED (32u*1024u*1024u)
#define ARABHA_UPLOAD_PLACEHOLDER "https://arabha-upload.bkscb7.workers.dev/v1/submissions"

/* SHA-256 مدمج صغير (بلا اعتماديات) */
typedef struct { unsigned h[8]; unsigned long long len; unsigned char buf[64]; size_t buflen; } Sha256;
static const unsigned SHA_K[64]={
 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
 0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
 0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
 0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
 0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define SHA_ROR(x,n) (((x)>>(n))|((x)<<(32-(n))))
static void sha256_block(Sha256* s,const unsigned char* p){
    unsigned w[64];
    for(int i=0;i<16;i++) w[i]=(p[i*4]<<24)|(p[i*4+1]<<16)|(p[i*4+2]<<8)|p[i*4+3];
    for(int i=16;i<64;i++){
        unsigned s0=SHA_ROR(w[i-15],7)^SHA_ROR(w[i-15],18)^(w[i-15]>>3);
        unsigned s1=SHA_ROR(w[i-2],17)^SHA_ROR(w[i-2],19)^(w[i-2]>>10);
        w[i]=w[i-16]+s0+w[i-7]+s1;
    }
    unsigned a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3],e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];
    for(int i=0;i<64;i++){
        unsigned S1=SHA_ROR(e,6)^SHA_ROR(e,11)^SHA_ROR(e,25);
        unsigned ch=(e&f)^((~e)&g);
        unsigned t1=h+S1+ch+SHA_K[i]+w[i];
        unsigned S0=SHA_ROR(a,2)^SHA_ROR(a,13)^SHA_ROR(a,22);
        unsigned maj=(a&b)^(a&c)^(b&c);
        unsigned t2=S0+maj;
        h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
    }
    s->h[0]+=a;s->h[1]+=b;s->h[2]+=c;s->h[3]+=d;s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;
}
static void sha256_hex(const unsigned char* data,size_t len,char out[65]){
    Sha256 s; s.h[0]=0x6a09e667;s.h[1]=0xbb67ae85;s.h[2]=0x3c6ef372;s.h[3]=0xa54ff53a;
    s.h[4]=0x510e527f;s.h[5]=0x9b05688c;s.h[6]=0x1f83d9ab;s.h[7]=0x5be0cd19;
    s.len=len; s.buflen=0;
    size_t i=0;
    while(i+64<=len){ sha256_block(&s,data+i); i+=64; }
    size_t rem=len-i;
    memcpy(s.buf,data+i,rem);
    s.buf[rem++]=0x80;
    if(rem>56){ memset(s.buf+rem,0,64-rem); sha256_block(&s,s.buf); rem=0; }
    memset(s.buf+rem,0,56-rem);
    unsigned long long bits=(unsigned long long)len*8;
    for(int k=0;k<8;k++) s.buf[56+k]=(unsigned char)(bits>>(56-8*k));
    sha256_block(&s,s.buf);
    static const char* hex="0123456789abcdef";
    for(int k=0;k<8;k++) for(int j=0;j<8;j++) out[k*8+j]=hex[(s.h[k]>>(28-4*j))&15];
    out[64]=0;
}

static int upload_ext_allowed(const char* name){
    static const char* exts[]={".txt",".json",".xml",".csv",".po",".pot",".properties",
        ".yaml",".yml",".toml",".lng",".lang",".strings",".ini",".cfg",NULL};
    size_t n=strlen(name);
    char low[512]; size_t c=n<sizeof(low)-1?n:sizeof(low)-1;
    for(size_t i=0;i<c;i++) low[i]=(char)tolower((unsigned char)name[i]);
    low[c]=0;
    for(int i=0;exts[i];i++){
        size_t e=strlen(exts[i]);
        if(c>e&&!strcmp(low+c-e,exts[i])) return 1;
    }
    return 0;
}
static int surface_other_lang(const char* rel){
    char low[1024]; size_t n=strlen(rel),c=n<sizeof(low)-1?n:sizeof(low)-1;
    for(size_t i=0;i<c;i++){ low[i]=(char)tolower((unsigned char)rel[i]); if(low[i]=='\\') low[i]='/'; }
    low[c]=0;
    static const char* codes[]={"fr","de","es","it","pt","ru","pl","cs","uk","tr","ko","ja","zh","nl","sv","da","fi","no","hu","ro","bg","hr","sr","sk","sl","et","lv","lt","el","he","id","th","vi","hi","fa","ur","ar",NULL};
    for(int i=0;codes[i];i++){
        char pat[16];
        _snprintf(pat,sizeof(pat),"/%s/",codes[i]); if(strstr(low,pat)) return 1;
        _snprintf(pat,sizeof(pat),"/%s.",codes[i]); if(strstr(low,pat)) return 1;
        _snprintf(pat,sizeof(pat),"_%s.",codes[i]); if(strstr(low,pat)) return 1;
        _snprintf(pat,sizeof(pat),"_%s/",codes[i]); if(strstr(low,pat)) return 1;
    }
    return 0;
}

/* بناء حزمة الرفع داخل مجلد الناتج. تُستدعى قبل تحرير عناصر الاستخراج. */
static void build_upload_package(const wchar_t* game_dir,const wchar_t* base,
                                 const char* base_u8,const char* engine,
                                 const char* mode,int smart,
                                 Entry** cand,int nc,int n_raw,
                                 ExtractResult* res){
    res->excluded_raw=n_raw;
    _snprintf(res->game_name,sizeof(res->game_name),"%s",base_u8);
    if(!smart && strcmp(mode,"surface")){
        _snprintf(res->upload_reason,sizeof(res->upload_reason),
            "الناتج خام كليًا، فالرفع معطّل حتى لا تُرسل ملفات لعبة. هذه اللعبة تحتاج ملف تعريف محرك أولًا. الحفظ المحلي باقٍ كما هو.");
        return;
    }
    Items payload={0};
    Str slim_csv={0};
    int use_en = g_slim_en_count>0;
    int slim_count = use_en?g_slim_en_count:g_slim_other_count;
    const char* source_lang = g_source_lang[0]?g_source_lang:(use_en?"en":"unknown");
    if(slim_count>0){
        str_add(&slim_csv,"key,lang,source,kind,text\r\n");
        str_add(&slim_csv,use_en?str_or_empty(&g_slim_en):str_or_empty(&g_slim_other));
        items_push_mem(&payload,"texts.csv",slim_csv.buf,slim_csv.len,0);
    }
    /* TextAssets: فقط ما لا مداخل له (غير مكرر مع texts.csv)، بلا تكرار محتوى،
       ولغة المصدر أولًا؛ إن لم يوجد منها شيء أُخذت اللغات الأخرى */
    char (*seen_hash)[65]=NULL; int n_seen=0,cap_seen=0;
    int ta_selected=0;
    for(int pass=0;pass<2&&ta_selected==0;pass++){
        for(int i=0;i<g_nmem;i++){
            MemFile* mf=&g_memfiles[i];
            if(mf->has_entries) continue;
            int is_source = !mf->lang[0]||!strcmp(mf->lang,"en")||!strcmp(mf->lang,source_lang);
            if(pass==0&&!is_source) continue;
            if(pass==1&&is_source) continue;
            char hash[65]; sha256_hex((unsigned char*)mf->data,mf->len,hash);
            int dup=0;
            for(int k=0;k<n_seen;k++) if(!strcmp(seen_hash[k],hash)){ dup=1; break; }
            if(dup) continue;
            if(n_seen>=cap_seen){ cap_seen=cap_seen?cap_seen*2:32; seen_hash=realloc(seen_hash,cap_seen*65); }
            memcpy(seen_hash[n_seen++],hash,65);
            items_push_mem(&payload,mf->name,mf->data,mf->len,0);
            ta_selected++;
        }
    }
    /* ملفات سطحية نصية بلغة المصدر، بلا تكرار محتوى */
    int surface_selected=0;
    for(int i=0;i<nc;i++){
        if(cand[i]->deep) continue;
        char* rel=wu8(cand[i]->rel);
        for(char* q=rel;*q;q++) if(*q=='\\') *q='/';
        if(!upload_ext_allowed(rel)||surface_other_lang(rel)){ free(rel); continue; }
        wchar_t full[MAX_PATH*2];
        _snwprintf(full,MAX_PATH*2,L"%s\\%s",game_dir,cand[i]->rel);
        unsigned char* data=read_slice_mem(full,0,(size_t)cand[i]->size);
        if(!data){ free(rel); continue; }
        char hash[65]; sha256_hex(data,(size_t)cand[i]->size,hash);
        free(data);
        int dup=0;
        for(int k=0;k<n_seen;k++) if(!strcmp(seen_hash[k],hash)){ dup=1; break; }
        if(dup){ free(rel); continue; }
        if(n_seen>=cap_seen){ cap_seen=cap_seen?cap_seen*2:32; seen_hash=realloc(seen_hash,cap_seen*65); }
        memcpy(seen_hash[n_seen++],hash,65);
        char name[MAX_PATH*2+16];
        _snprintf(name,sizeof(name),"surface/%s",rel);
        Item item; memset(&item,0,sizeof(item));
        item.name=strdup(name); item.e=cand[i]; item.offset=0; item.length=cand[i]->size;
        item.chunk_idx=1; item.chunk_count=1;
        items_push(&payload,item);
        surface_selected++;
        free(rel);
    }
    free(seen_hash);
    if(slim_count==0&&ta_selected==0&&surface_selected==0){
        _snprintf(res->upload_reason,sizeof(res->upload_reason),
            "لا نصوص بلغة المصدر قابلة للرفع في هذا الناتج. اللعبة تحتاج ملف تعريف محرك، والحفظ المحلي باقٍ كما هو.");
        for(int i=0;i<payload.n;i++) free(payload.v[i].name);
        free(payload.v); str_free(&slim_csv);
        return;
    }
    if(slim_count==0){
        /* لا مداخل مفككة: texts.json يوثق الملفات النصية المرفقة */
        Str tj={0};
        char* eb=json_escape(base_u8);
        str_addf(&tj,"{\"extractor\":\"arabha-extractor-6.7\",\"game\":\"%s\",\"mode\":\"%s\",\"source_language\":\"%s\",\"files\":[",
                 eb,mode,source_lang);
        free(eb);
        for(int i=0;i<payload.n;i++){
            char* en=json_escape(payload.v[i].name);
            str_addf(&tj,"%s\"%s\"",i?",":"",en);
            free(en);
        }
        str_add(&tj,"]}\n");
        /* يُحفظ في Str ثابت حتى نهاية البناء */
        static Str keep_tj;
        str_free(&keep_tj); keep_tj=tj;
        items_push_mem(&payload,"texts.json",keep_tj.buf,keep_tj.len,0);
    }
    res->upload_text_count = slim_count>0?slim_count:(ta_selected+surface_selected);
    res->slim_bytes = slim_csv.len;
    res->all_lang_bytes = g_csv_rows.len;

    /* تقرير معقّم بلا مسارات شخصية */
    Str rep_txt={0}, rep_json={0};
    str_addf(&rep_txt,"تقرير استخراج عرّبها 5 (نسخة الرفع)\r\nاللعبة: %s\r\nالمحرك: %s\r\nالوضع: %s\r\nلغة المصدر: %s\r\nنصوص لغة المصدر بعد إزالة المكرر: %d\r\nTextAssets مرفقة: %d\r\nملفات سطحية مرفقة: %d\r\nملفات خام مستبعدة من الرفع: %d\r\nلم يُعدَّل أي ملف في اللعبة.\r\n",
             base_u8,engine,mode,source_lang,slim_count,ta_selected,surface_selected,n_raw);
    char* eb=json_escape(base_u8);
    str_addf(&rep_json,"{\"extractor\":\"arabha-extractor-6.7\",\"game\":\"%s\",\"engine\":\"%s\",\"mode\":\"%s\",\"source_language\":\"%s\",\"source_texts\":%d,\"text_assets\":%d,\"surface_files\":%d,\"excluded_raw\":%d}\n",
             eb,engine,mode,source_lang,slim_count,ta_selected,surface_selected,n_raw);
    free(eb);

    /* manifest ببصمات كل ملف عدا نفسه */
    Str manifest={0};
    char* gb=json_escape(base_u8);
    str_addf(&manifest,"{\n  \"game\": \"%s\",\n  \"engine\": \"%s\",\n  \"extractor\": \"arabha-extractor-6.7\",\n  \"mode\": \"%s\",\n  \"source_language\": \"%s\",\n  \"text_count\": %d,\n  \"consent_required\": true,\n  \"files\": [",
             gb,engine,mode,source_lang,res->upload_text_count);
    free(gb);
    unsigned long long uncompressed=0;
    int listed=0;
    /* التقريران يضيفهما zip_write */
    const char* rep_names[2]={"_arabha-report.txt","_arabha-report.json"};
    Str* reps[2]={&rep_txt,&rep_json};
    for(int i=0;i<2;i++){
        char hash[65]; sha256_hex((unsigned char*)reps[i]->buf,reps[i]->len,hash);
        str_addf(&manifest,"%s\n    {\"path\": \"%s\", \"size\": %llu, \"sha256\": \"%s\"}",
                 listed?",":"",rep_names[i],(unsigned long long)reps[i]->len,hash);
        uncompressed+=reps[i]->len; listed++;
    }
    for(int i=0;i<payload.n;i++){
        Item* it=&payload.v[i];
        unsigned char* data=NULL; size_t len=0; int owned=0;
        if(it->mem){ data=(unsigned char*)it->mem; len=it->mem_len; }
        else{
            wchar_t full[MAX_PATH*2];
            _snwprintf(full,MAX_PATH*2,L"%s\\%s",game_dir,it->e->rel);
            data=read_slice_mem(full,it->offset,(size_t)it->length);
            len=(size_t)it->length; owned=1;
        }
        char hash[65]; sha256_hex(data?data:(unsigned char*)"",data?len:0,hash);
        if(owned) free(data);
        char* en=json_escape(it->name);
        str_addf(&manifest,"%s\n    {\"path\": \"%s\", \"size\": %llu, \"sha256\": \"%s\"}",
                 listed?",":"",en,(unsigned long long)it->length,hash);
        free(en);
        uncompressed+=it->length; listed++;
    }
    str_add(&manifest,"\n  ]\n}\n");
    items_push_mem(&payload,"manifest.json",manifest.buf,manifest.len,0);
    uncompressed+=manifest.len;
    res->upload_uncompressed=uncompressed;
    res->upload_files=listed+1;

    /* قائمة ملفات للمعاينة */
    Str list={0};
    str_add(&list,"_arabha-report.txt\n_arabha-report.json\n");
    for(int i=0;i<payload.n;i++){ str_add(&list,payload.v[i].name); str_add(&list,"\n"); }
    _snprintf(res->upload_file_list,sizeof(res->upload_file_list),"%s",str_or_empty(&list));
    str_free(&list);

    _snwprintf(res->upload_zip,MAX_PATH*2,L"%s\\Arabha-Upload-%s.zip",res->out_folder,base);
    int suffix=2;
    while(GetFileAttributesW(res->upload_zip)!=INVALID_FILE_ATTRIBUTES)
        _snwprintf(res->upload_zip,MAX_PATH*2,L"%s\\Arabha-Upload-%s-%d.zip",res->out_folder,base,suffix++);
    int ok=zip_write(res->upload_zip,game_dir,payload.v,payload.n,rep_txt.buf,rep_json.buf);
    /* نسخة manifest بجانب الحزمة للمعاينة المحلية */
    _snwprintf(res->upload_manifest,MAX_PATH*2,L"%s\\Arabha-Upload-%s.manifest.json",res->out_folder,base);
    FILE* mf=_wfopen(res->upload_manifest,L"wb");
    if(mf){ fwrite(manifest.buf,1,manifest.len,mf); fclose(mf); }
    if(ok){
        FILE* zf=_wfopen(res->upload_zip,L"rb");
        if(zf){ _fseeki64(zf,0,SEEK_END); res->upload_bytes=(unsigned long long)_ftelli64(zf); fclose(zf); }
    }
    for(int i=0;i<payload.n;i++) free(payload.v[i].name);
    free(payload.v);
    str_free(&slim_csv); str_free(&rep_txt); str_free(&rep_json); str_free(&manifest);
    if(!ok||res->upload_bytes==0){
        _snprintf(res->upload_reason,sizeof(res->upload_reason),"تعذر بناء حزمة الرفع محليًا. الحفظ المحلي باقٍ كما هو.");
        return;
    }
    if(res->upload_bytes>UPLOAD_MAX_COMPRESSED||uncompressed>UPLOAD_MAX_UNCOMPRESSED){
        _snprintf(res->upload_reason,sizeof(res->upload_reason),
            "حزمة النصوص أكبر من حد الرفع (مضغوطة %.2f ميجا، والحد 10 ميجا). بقيت محفوظة محليًا، وتحتاج تقسيمًا أو ملف تعريف أدق قبل الرفع.",
            res->upload_bytes/1048576.0);
        return;
    }
    res->upload_ready=1;
}

/* عنوان الرفع: متغير بيئة للاختبار، ثم arabha-upload.ini بجانب exe،
   ثم placeholder لا يرسل لجهة عشوائية قبل إطلاق الخدمة */
static void upload_endpoint(char* out,size_t cap){
    wchar_t env[1024]={0};
    DWORD n=GetEnvironmentVariableW(L"ARABHA_UPLOAD_URL",env,1024);
    if(n>0&&n<1024){ char* s=wu8(env); _snprintf(out,cap,"%s",s); free(s); return; }
    wchar_t exe[MAX_PATH*2]={0};
    GetModuleFileNameW(NULL,exe,MAX_PATH*2);
    wchar_t* slash=wcsrchr(exe,L'\\');
    if(slash){
        wcscpy(slash+1,L"arabha-upload.ini");
        FILE* f=_wfopen(exe,L"rb");
        if(f){
            char buf[4096]; size_t got=fread(buf,1,sizeof(buf)-1,f); fclose(f); buf[got]=0;
            char* p=strstr(buf,"endpoint=");
            if(p){
                p+=9;
                while(*p==' '||*p=='\t') p++;
                size_t j=0;
                while(p[j]&&p[j]!='\r'&&p[j]!='\n'&&j+1<cap){ out[j]=p[j]; j++; }
                out[j]=0;
                while(j>0&&(out[j-1]==' '||out[j-1]=='\t')) out[--j]=0;
                if(out[0]) return;
            }
        }
    }
    _snprintf(out,cap,"%s",ARABHA_UPLOAD_PLACEHOLDER);
}

static int json_get_string(const char* json,const char* key,char* out,size_t cap){
    char pat[64]; _snprintf(pat,sizeof(pat),"\"%s\"",key);
    const char* p=strstr(json,pat);
    if(!p) return 0;
    p=strchr(p+strlen(pat),':');
    if(!p) return 0;
    p++;
    while(*p==' '||*p=='\t') p++;
    if(*p!='"') return 0;
    p++;
    size_t j=0;
    while(*p&&*p!='"'&&j+1<cap){
        if(*p=='\\'&&p[1]) p++;
        out[j++]=*p++;
    }
    out[j]=0;
    return j>0;
}

/* رفع الحزمة بعد موافقة صريحة. يعيد 1 عند قبول الخادم، ورسالة عربية في msg */
static int do_upload(ExtractResult* res,char* msg,size_t msgcap){
    if(!res->upload_ready){
        _snprintf(msg,msgcap,"%s",res->upload_reason[0]?res->upload_reason:"لا حزمة رفع جاهزة.");
        return 0;
    }
    char endpoint[1024]; upload_endpoint(endpoint,sizeof(endpoint));
    if(strstr(endpoint,"upload.arabha.example")||strchr(endpoint,'<')){
        _snprintf(msg,msgcap,
            "خدمة رفع عرّبها لم تُطلق بعد، فلم يُرسل شيء. حزمة النصوص جاهزة محليًا:\r\n%s\r\nعند إطلاق الخدمة ضع عنوانها في arabha-upload.ini بجانب التطبيق ثم ارفع.",
            wu8(res->upload_zip));
        return 0;
    }
    int secure=0; const char* rest=NULL;
    if(!strncmp(endpoint,"https://",8)){ secure=1; rest=endpoint+8; }
    else if(!strncmp(endpoint,"http://",7)){ rest=endpoint+7; }
    else{ _snprintf(msg,msgcap,"عنوان الرفع غير صالح. يجب أن يبدأ بـ https://"); return 0; }
    char hostport[512]; const char* path="/v1/submissions";
    const char* slash=strchr(rest,'/');
    size_t hlen=slash?(size_t)(slash-rest):strlen(rest);
    if(hlen==0||hlen>=sizeof(hostport)){ _snprintf(msg,msgcap,"عنوان الرفع غير صالح."); return 0; }
    memcpy(hostport,rest,hlen); hostport[hlen]=0;
    if(slash&&slash[1]) path=slash;
    char host[512]; int port=secure?443:80;
    _snprintf(host,sizeof(host),"%s",hostport);
    char* colon=strrchr(host,':');
    if(colon&&colon[1]){ port=atoi(colon+1); *colon=0; }
    if(!secure&&strcmp(host,"localhost")&&strcmp(host,"127.0.0.1")){
        _snprintf(msg,msgcap,"الرفع بلا تشفير ممنوع إلا لخادم اختبار محلي. استعمل عنوان https://");
        return 0;
    }
    /* قراءة الحزمة */
    FILE* zf=_wfopen(res->upload_zip,L"rb");
    if(!zf){ _snprintf(msg,msgcap,"تعذر فتح حزمة الرفع المحلية."); return 0; }
    _fseeki64(zf,0,SEEK_END); long long zlen=_ftelli64(zf); _fseeki64(zf,0,SEEK_SET);
    unsigned char* zip=malloc((size_t)zlen);
    if(fread(zip,1,(size_t)zlen,zf)!=(size_t)zlen){ fclose(zf); free(zip); _snprintf(msg,msgcap,"تعذر قراءة حزمة الرفع."); return 0; }
    fclose(zf);
    char zip_hash[65]; sha256_hex(zip,(size_t)zlen,zip_hash);
    char boundary[80];
    _snprintf(boundary,sizeof(boundary),"----ArabhaUpload%lu%lu",(unsigned long)GetTickCount(),(unsigned long)GetCurrentProcessId());
    Str head={0}, tail={0};
    str_addf(&head,"--%s\r\nContent-Disposition: form-data; name=\"consent\"\r\n\r\nyes\r\n",boundary);
    str_addf(&head,"--%s\r\nContent-Disposition: form-data; name=\"game\"\r\n\r\n%s\r\n",boundary,res->game_name);
    str_addf(&head,"--%s\r\nContent-Disposition: form-data; name=\"engine\"\r\n\r\n%s\r\n",boundary,res->engine);
    str_addf(&head,"--%s\r\nContent-Disposition: form-data; name=\"text_count\"\r\n\r\n%d\r\n",boundary,res->upload_text_count);
    str_addf(&head,"--%s\r\nContent-Disposition: form-data; name=\"package_sha256\"\r\n\r\n%s\r\n",boundary,zip_hash);
    str_addf(&head,"--%s\r\nContent-Disposition: form-data; name=\"package\"; filename=\"Arabha-Upload.zip\"\r\nContent-Type: application/zip\r\n\r\n",boundary);
    str_addf(&tail,"\r\n--%s--\r\n",boundary);
    size_t total=head.len+(size_t)zlen+tail.len;

    int ok=0; DWORD status=0; char* resp=NULL; size_t resp_len=0;
    wchar_t* whost=u8w(host); wchar_t* wpath=u8w(path);
    HINTERNET session=WinHttpOpen(L"ArabhaExtractor/6.2",WINHTTP_ACCESS_TYPE_NO_PROXY,
                                  WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    HINTERNET conn=session?WinHttpConnect(session,whost,(INTERNET_PORT)port,0):NULL;
    HINTERNET req=conn?WinHttpOpenRequest(conn,L"POST",wpath,NULL,WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          secure?WINHTTP_FLAG_SECURE:0):NULL;
    if(req){
        WinHttpSetTimeouts(req,15000,15000,60000,60000);
        char ctype[160];
        _snprintf(ctype,sizeof(ctype),"Content-Type: multipart/form-data; boundary=%s",boundary);
        wchar_t* wctype=u8w(ctype);
        if(WinHttpSendRequest(req,wctype,(DWORD)-1,WINHTTP_NO_REQUEST_DATA,0,(DWORD)total,0)&&
           WinHttpWriteData(req,head.buf,(DWORD)head.len,NULL)&&
           WinHttpWriteData(req,zip,(DWORD)zlen,NULL)&&
           WinHttpWriteData(req,tail.buf,(DWORD)tail.len,NULL)&&
           WinHttpReceiveResponse(req,NULL)){
            DWORD sz=sizeof(status);
            WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX,&status,&sz,WINHTTP_NO_HEADER_INDEX);
            size_t cap=65536; resp=malloc(cap+1);
            DWORD got=0;
            while(resp_len<cap&&WinHttpReadData(req,resp+resp_len,(DWORD)(cap-resp_len),&got)&&got>0)
                resp_len+=got;
            resp[resp_len]=0;
        }
        free(wctype);
    }
    if(req) WinHttpCloseHandle(req);
    if(conn) WinHttpCloseHandle(conn);
    if(session) WinHttpCloseHandle(session);
    free(whost); free(wpath);
    str_free(&head); str_free(&tail); free(zip);

    if(!resp){
        _snprintf(msg,msgcap,"تعذر الاتصال بخدمة عرّبها (رمز ويندوز %lu). لم يصل شيء، وحزمتك باقية محليًا للرفع لاحقًا.",
                  (unsigned long)GetLastError());
        return 0;
    }
    char id[128]={0},token[256]={0},state[64]={0};
    json_get_string(resp,"id",id,sizeof(id));
    json_get_string(resp,"receipt_token",token,sizeof(token));
    json_get_string(resp,"status",state,sizeof(state));
    if((status==200||status==201)&&id[0]){
        ok=1;
        int duplicate=strstr(resp,"\"duplicate\":true")||strstr(resp,"\"duplicate\": true");
        /* إيصال محلي بجانب الحزمة */
        wchar_t receipt[MAX_PATH*2];
        _snwprintf(receipt,MAX_PATH*2,L"%s\\Arabha-Upload-receipt.txt",res->out_folder);
        FILE* rf=_wfopen(receipt,L"wb");
        if(rf){
            fprintf(rf,"طلب تعريب عرّبها\r\nاللعبة: %s\r\nرقم الطلب: %s\r\nرمز الإيصال: %s\r\nالحالة: %s\r\nاحتفظ برمز الإيصال ولا تشاركه؛ به تتابع حالة طلبك.\r\n",
                    res->game_name,id,token,state);
            fclose(rf);
        }
        _snprintf(msg,msgcap,
            "%s\r\nرقم الطلب: %s\r\nرمز الإيصال: %s\r\nالحالة: %s\r\nحُفظ الإيصال في مجلد الناتج. احتفظ بالرمز ولا تشاركه.",
            duplicate?"هذه الحزمة موجودة عند عرّبها من قبل، فرُبط رفعك بالطلب نفسه دون نسخة ثانية.":
                      "وصلت نصوص لعبتك إلى عرّبها ودخلت طابور المراجعة.",
            id,token[0]?token:"(لم يرجع)",state[0]?state:"quarantined");
    }else if(status==413){
        _snprintf(msg,msgcap,"الخادم رفض الحزمة لأنها أكبر من حد الرفع. بقيت محفوظة محليًا.");
    }else if(status==422){
        _snprintf(msg,msgcap,"الخادم رفض الحزمة بعد فحصها (بنية أو ملفات غير مسموحة). لم تُخزن نصوصك، والحزمة باقية محليًا.");
    }else if(status==429){
        _snprintf(msg,msgcap,"رفعت كثيرًا في وقت قصير. جرّب بعد ساعة، وحزمتك باقية محليًا.");
    }else{
        _snprintf(msg,msgcap,"الخادم رد بخطأ (%lu). لم يكتمل الرفع، وحزمتك باقية محليًا للتجربة لاحقًا.",status);
    }
    free(resp);
    return ok;
}

/* ---------- اكتشاف Steam ---------- */
typedef struct { wchar_t* name; wchar_t* path; HICON icon; int icon_tried; } Game;
static HICON game_icon(Game* g){
    if(g->icon_tried) return g->icon;
    g->icon_tried=1;
    wchar_t pat[MAX_PATH*2];
    _snwprintf(pat,MAX_PATH*2,L"%s\\*.exe",g->path);
    /* إن لم يوجد تنفيذي بالجذر جرّب مجلدات فرعية مستوى واحد */
    WIN32_FIND_DATAW tfd; HANDLE th=FindFirstFileW(pat,&tfd);
    if(th==INVALID_HANDLE_VALUE){
        wchar_t dpat[MAX_PATH*2];
        _snwprintf(dpat,MAX_PATH*2,L"%s\\*",g->path);
        WIN32_FIND_DATAW dfd; HANDLE dh=FindFirstFileW(dpat,&dfd);
        if(dh!=INVALID_HANDLE_VALUE){
            do{
                if(!(dfd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) continue;
                if(!wcscmp(dfd.cFileName,L".")||!wcscmp(dfd.cFileName,L"..")) continue;
                wchar_t sub[MAX_PATH*2];
                _snwprintf(sub,MAX_PATH*2,L"%s\\%s",g->path,dfd.cFileName);
                Game tmp={0}; tmp.path=sub;
                /* بحث أيقونة داخل المجلد الفرعي مباشرة */
                wchar_t spat[MAX_PATH*2];
                _snwprintf(spat,MAX_PATH*2,L"%s\\*.exe",sub);
                WIN32_FIND_DATAW sfd; HANDLE sh=FindFirstFileW(spat,&sfd);
                if(sh!=INVALID_HANDLE_VALUE){
                    do{
                        wchar_t low[512]; _snwprintf(low,512,L"%s",sfd.cFileName);
                        for(wchar_t* p=low;*p;p++) *p=towlower(*p);
                        if(wcsstr(low,L"uninstall")||wcsstr(low,L"crash")||wcsstr(low,L"setup")) continue;
                        wchar_t full[MAX_PATH*2];
                        _snwprintf(full,MAX_PATH*2,L"%s\\%s",sub,sfd.cFileName);
                        HICON big=NULL, small=NULL;
                        if(ExtractIconExW(full,0,&big,&small,1)>0){
                            g->icon=big?big:small;
                            if(big&&small) DestroyIcon(small);
                            break;
                        }
                    }while(FindNextFileW(sh,&sfd));
                    FindClose(sh);
                }
                if(g->icon) break;
            }while(FindNextFileW(dh,&dfd));
            FindClose(dh);
        }
        return g->icon;
    }
    FindClose(th);
    WIN32_FIND_DATAW fd; HANDLE h=FindFirstFileW(pat,&fd);
    if(h==INVALID_HANDLE_VALUE) return NULL;
    do{
        wchar_t low[512]; _snwprintf(low,512,L"%s",fd.cFileName);
        for(wchar_t* p=low;*p;p++) *p=towlower(*p);
        if(wcsstr(low,L"uninstall")||wcsstr(low,L"crash")||wcsstr(low,L"setup")) continue;
        wchar_t full[MAX_PATH*2];
        _snwprintf(full,MAX_PATH*2,L"%s\\%s",g->path,fd.cFileName);
        HICON big=NULL, small=NULL;
        if(ExtractIconExW(full,0,&big,&small,1)>0){
            g->icon=big?big:small;
            if(big&&small) DestroyIcon(small);
            break;
        }
    }while(FindNextFileW(h,&fd));
    FindClose(h);
    return g->icon;
}
static Game* g_games=NULL; static int g_ngames=0, g_games_cap=0;
static void add_game(const wchar_t* name, const wchar_t* path){
    for(int i=0;i<g_ngames;i++) if(!_wcsicmp(g_games[i].path,path)) return;
    if(g_ngames>=g_games_cap){ g_games_cap=g_games_cap?g_games_cap*2:64; g_games=realloc(g_games,g_games_cap*sizeof(Game)); }
    g_games[g_ngames].name=wdup(name); g_games[g_ngames].icon=NULL; g_games[g_ngames].icon_tried=0;
    g_games[g_ngames].path=wdup(path);
    g_ngames++;
}
static void scan_library(const wchar_t* lib){
    wchar_t common[MAX_PATH*2];
    _snwprintf(common,MAX_PATH*2,L"%s\\steamapps\\common\\*",lib);
    WIN32_FIND_DATAW fd; HANDLE h=FindFirstFileW(common,&fd);
    if(h==INVALID_HANDLE_VALUE) return;
    do{
        if(!(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) continue;
        if(!wcscmp(fd.cFileName,L".")||!wcscmp(fd.cFileName,L"..")) continue;
        wchar_t full[MAX_PATH*2];
        _snwprintf(full,MAX_PATH*2,L"%s\\steamapps\\common\\%s",lib,fd.cFileName);
        add_game(fd.cFileName,full);
    }while(FindNextFileW(h,&fd));
    FindClose(h);
}
static void parse_libraryfolders(const wchar_t* steam_root){
    wchar_t vdf[MAX_PATH*2];
    _snwprintf(vdf,MAX_PATH*2,L"%s\\steamapps\\libraryfolders.vdf",steam_root);
    FILE* f=_wfopen(vdf,L"rb");
    if(!f) return;
    fseek(f,0,SEEK_END); long len=ftell(f); fseek(f,0,SEEK_SET);
    char* buf=malloc(len+1); fread(buf,1,len,f); fclose(f); buf[len]=0;
    char* p=buf;
    while((p=strstr(p,"\"path\""))!=NULL){
        p+=6;
        char* q1=strchr(p,'"'); if(!q1) break;
        char* q2=strchr(q1+1,'"'); if(!q2) break;
        /* فك هروب \\ */
        char path[MAX_PATH*2]; int j=0;
        for(char* s=q1+1;s<q2 && j<MAX_PATH*2-1;s++){
            if(*s=='\\' && s+1<q2 && s[1]=='\\') s++;
            path[j++]=*s;
        }
        path[j]=0;
        wchar_t* w=u8w(path);
        scan_library(w);
        free(w);
        p=q2+1;
    }
    free(buf);
}
static void discover_steam(void){
    g_ngames=0;
    wchar_t steam[MAX_PATH]={0}; DWORD sz=sizeof(steam);
    HKEY key;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,L"Software\\Valve\\Steam",0,KEY_READ,&key)==ERROR_SUCCESS){
        RegQueryValueExW(key,L"SteamPath",NULL,NULL,(BYTE*)steam,&sz);
        RegCloseKey(key);
    }
    if(!steam[0] && RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\WOW6432Node\\Valve\\Steam",0,KEY_READ,&key)==ERROR_SUCCESS){
        sz=sizeof(steam);
        RegQueryValueExW(key,L"InstallPath",NULL,NULL,(BYTE*)steam,&sz);
        RegCloseKey(key);
    }
    if(!steam[0]) wcscpy(steam,L"C:\\Program Files (x86)\\Steam");
    for(wchar_t* p=steam;*p;p++) if(*p==L'/') *p=L'\\';
    scan_library(steam);
    parse_libraryfolders(steam);
}

/* ---------- الواجهة (v6: منتج عام بهوية متجر عرّبها) ----------
   داكن هادئ بلمسة نحاسية وبطاقات نظيفة، عربي أولًا وRTL، خطوات مرقمة
   تشرح نفسها: اختر اللعبة، استخرج النصوص، عاين وارفع بموافقتك.
   الاستخراج والرفع بخيط خلفي حتى لا تتجمد الواجهة ولا يتكرر الضغط. */
#define ID_REFRESH 101
#define ID_BROWSE 102
#define ID_EXTRACT 103
#define ID_OPEN 104
#define ID_COPY 105
#define ID_LIST 106
#define ID_BROWSE_SAVE 107
#define ID_RAW 108
#define ID_UPLOAD 109
#define ID_SEARCH 110
#define WM_APP_EXTRACT_DONE (WM_APP+1)
#define WM_APP_UPLOAD_DONE  (WM_APP+2)
#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501
#endif

/* لوحة متجر عرّبها: بني داكن هادئ، كريمي، نحاسي */
#define COL_BG       RGB(23,19,16)
#define COL_CARD     RGB(33,27,23)
#define COL_CARD2    RGB(28,23,19)
#define COL_BORDER   RGB(62,50,42)
#define COL_CREAM    RGB(242,233,220)
#define COL_MUTED    RGB(206,190,168)
#define COL_FAINT    RGB(168,152,132)
#define COL_COPPER   RGB(216,164,106)
#define COL_COPPER_D RGB(169,113,63)
#define COL_ON_COPPER RGB(38,26,16)
#define COL_SEL      RGB(74,54,36)

static HWND hList,hStatus,hSaveDir,hBtnExtract,hBtnOpen,hBtnCopy,hChkRaw,hBtnUpload;
static HWND hSearch,hSearchLabel,hTitle,hSubtitle,hCard1Head,hCount,hCard2Head,hSaveLabel;
static HWND hCard3Head,hPrivacy,hUploadHint,hStatusLabel,hFooter,hEmpty,hBtnRefresh,hBtnBrowse,hBtnSave;
static ExtractResult g_last_res; static int g_has_res=0, g_uploaded=0, g_busy=0;
static wchar_t g_last_out[MAX_PATH*2]={0};
static wchar_t g_manual[MAX_PATH*2]={0};
static wchar_t g_save_dir[MAX_PATH*2]={0};
static int g_dpi=96;
static RECT rCard1,rCard2,rCard3,rSteps[3],rProgress,rBrand;
static HBRUSH brBg,brCard,brCard2,brSel;
static HFONT fTitle,fSub,fHead,fBody,fSmall,fBtn,fBtnBig,fList,fStep;

static int S(int v){ return MulDiv(v,g_dpi,96); }
static HFONT make_font(int size,int bold){
    return CreateFontW(-S(size),0,0,0,bold?FW_BOLD:FW_NORMAL,0,0,0,ARABIC_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
}
static void set_status(const char* utf8){
    wchar_t* w=u8w(utf8);
    SetWindowTextW(hStatus,L"");
    RedrawWindow(hStatus,NULL,NULL,RDW_INVALIDATE|RDW_ERASE|RDW_UPDATENOW);
    SetWindowTextW(hStatus,w);
    free(w);
    RedrawWindow(hStatus,NULL,NULL,RDW_INVALIDATE|RDW_ERASE|RDW_UPDATENOW);
}
static void set_text(HWND c,const char* utf8){
    wchar_t* w=u8w(utf8);
    SetWindowTextW(c,w);
    free(w);
    InvalidateRect(c,NULL,TRUE);
}
static HWND add_label(HWND parent,const char* text,int align){
    wchar_t* t=u8w(text);
    HWND c=CreateWindowExW(WS_EX_RTLREADING,L"STATIC",t,
        WS_CHILD|WS_VISIBLE|align,0,0,10,10,parent,NULL,NULL,NULL);
    free(t); return c;
}
/* زر مرسوم يدويًا: رئيسي نحاسي أو ثانوي داكن، بحالات hover/ضغط/تعطيل/تركيز */
static LRESULT CALLBACK BtnProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    WNDPROC old=(WNDPROC)GetPropW(hwnd,L"ArabhaOldProc");
    if(msg==WM_MOUSEMOVE){
        if(!GetWindowLongPtrW(hwnd,GWLP_USERDATA)){
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,1);
            TRACKMOUSEEVENT tme={sizeof(tme),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd,NULL,TRUE);
        }
    }else if(msg==WM_MOUSELEAVE){
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        InvalidateRect(hwnd,NULL,TRUE);
    }
    return CallWindowProcW(old,hwnd,msg,wp,lp);
}
static HWND add_button(HWND parent,const char* text,int id,int primary){
    wchar_t* t=u8w(text);
    HWND c=CreateWindowExW(0,L"BUTTON",t,
        WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,10,10,parent,(HMENU)(INT_PTR)id,NULL,NULL);
    free(t);
    SetWindowLongPtrW(c,GWLP_USERDATA,0);
    /* نحفظ الإجراء الأصلي بعد خانة hover بلا تخصيص إضافي: نستعمل خاصية نافذة */
    WNDPROC old=(WNDPROC)SetWindowLongPtrW(c,GWLP_WNDPROC,(LONG_PTR)BtnProc);
    SetPropW(c,L"ArabhaOldProc",(HANDLE)old);
    SetPropW(c,L"ArabhaPrimary",(HANDLE)(INT_PTR)primary);
    return c;
}
static int btn_primary(HWND c){ return (int)(INT_PTR)GetPropW(c,L"ArabhaPrimary"); }

static int current_step(void){
    if(g_uploaded) return 3;
    if(g_has_res) return 3;
    if(g_manual[0]) return 2;
    int sel=(int)SendMessageW(hList,LB_GETCURSEL,0,0);
    return sel>=0?2:1;
}
static void update_ui_state(HWND hwnd){
    int sel=(int)SendMessageW(hList,LB_GETCURSEL,0,0);
    int has_sel=g_manual[0]!=0||sel>=0;
    EnableWindow(hBtnExtract,!g_busy&&has_sel);
    EnableWindow(hBtnUpload,!g_busy&&g_has_res&&g_last_res.upload_ready&&!g_uploaded);
    EnableWindow(hBtnOpen,!g_busy&&g_last_out[0]);
    EnableWindow(hBtnCopy,!g_busy&&g_last_out[0]);
    EnableWindow(hBtnRefresh,!g_busy);
    EnableWindow(hBtnBrowse,!g_busy);
    EnableWindow(hBtnSave,!g_busy);
    EnableWindow(hChkRaw,!g_busy);
    EnableWindow(hList,!g_busy);
    EnableWindow(hSearch,!g_busy);
    int shown=(int)SendMessageW(hList,LB_GETCOUNT,0,0);
    ShowWindow(hEmpty,shown==0?SW_SHOW:SW_HIDE);
    char buf[160];
    if(g_ngames==0) snprintf(buf,sizeof(buf),"لا ألعاب Steam");
    else if(shown==g_ngames) snprintf(buf,sizeof(buf),"%d لعبة",g_ngames);
    else snprintf(buf,sizeof(buf),"%d من %d لعبة",shown,g_ngames);
    set_text(hCount,buf);
    if(g_busy) set_text(hUploadHint,"جارٍ العمل… انتظر حتى تنتهي العملية الحالية.");
    else if(g_uploaded) set_text(hUploadHint,"تم الرفع ووصل طلبك. احتفظ برقم الطلب ورمز الإيصال من رسالة الحالة.");
    else if(g_has_res&&g_last_res.upload_ready)
        set_text(hUploadHint,"حزمة النصوص جاهزة. اضغط الزر لمعاينة ما سيُرفع بالضبط قبل أي إرسال.");
    else if(g_has_res) set_text(hUploadHint,g_last_res.upload_reason[0]?g_last_res.upload_reason:
        "لا حزمة رفع جاهزة من هذا الاستخراج؛ الناتج المحلي محفوظ في مجلده.");
    else set_text(hUploadHint,"يُفعَّل زر الرفع بعد استخراج ناجح. لن يُرسل شيء قبل معاينتك وموافقتك.");
    InvalidateRect(hwnd,&rProgress,TRUE);
    for(int i=0;i<3;i++) InvalidateRect(hwnd,&rSteps[i],TRUE);
}

static void filter_list(void){
    wchar_t query[128]={0};
    GetWindowTextW(hSearch,query,128);
    wchar_t qlow[128]; wcscpy(qlow,query); wlower(qlow);
    SendMessageW(hList,LB_RESETCONTENT,0,0);
    for(int i=0;i<g_ngames;i++){
        if(qlow[0]){
            wchar_t nlow[512]; _snwprintf(nlow,512,L"%s",g_games[i].name); wlower(nlow);
            if(!wcsstr(nlow,qlow)) continue;
        }
        int idx=(int)SendMessageW(hList,LB_ADDSTRING,0,(LPARAM)g_games[i].name);
        SendMessageW(hList,LB_SETITEMDATA,idx,i);
    }
}
static void refresh_list(HWND hwnd){
    discover_steam();
    filter_list();
    if(g_ngames==0)
        set_status("ما لقينا ألعاب Steam على هذا الجهاز.\r\n"
                   "وش تسوي؟ اضغط «اختيار مجلد لعبة يدويًا» واختر مجلد أي لعبة مثبتة عندك، ثم «استخراج النصوص».");
    else{
        char msg[512];
        snprintf(msg,sizeof(msg),
            "أهلًا بك في مستخرج عرّبها.\r\nلقينا %d لعبة مثبتة على Steam. اختر اللعبة اللي تبي تعريبها من القائمة، أو ابحث عنها، ثم اضغط «استخراج النصوص».",
            g_ngames);
        set_status(msg);
    }
    update_ui_state(hwnd);
}
static const wchar_t* selected_game(void){
    if(g_manual[0]) return g_manual;
    int sel=(int)SendMessageW(hList,LB_GETCURSEL,0,0);
    if(sel<0) return NULL;
    int gi=(int)SendMessageW(hList,LB_GETITEMDATA,sel,0);
    if(gi>=0&&gi<g_ngames) return g_games[gi].path;
    return NULL;
}

/* ---------- عمل خلفي: استخراج ورفع بلا تجميد ولا ضغط مكرر ---------- */
typedef struct {
    HWND hwnd; wchar_t dir[MAX_PATH*2]; wchar_t save[MAX_PATH*2];
    int raw, ok; ExtractResult res;
} ExtractJob;
static DWORD WINAPI extract_thread(LPVOID p){
    ExtractJob* j=(ExtractJob*)p;
    j->ok=do_extract(j->dir,j->save,j->raw,&j->res);
    PostMessageW(j->hwnd,WM_APP_EXTRACT_DONE,0,(LPARAM)j);
    return 0;
}
static void on_extract(HWND hwnd){
    if(g_busy) return;
    const wchar_t* dir=selected_game();
    if(!dir){
        set_status("اختر لعبة أولًا من القائمة، أو اضغط «اختيار مجلد لعبة يدويًا».\r\nبعدها يشتغل زر «استخراج النصوص».");
        SetFocus(hList);
        return;
    }
    if(!g_save_dir[0])
        SHGetFolderPathW(NULL,CSIDL_DESKTOPDIRECTORY,NULL,0,g_save_dir);
    ExtractJob* j=calloc(1,sizeof(ExtractJob));
    j->hwnd=hwnd;
    _snwprintf(j->dir,MAX_PATH*2,L"%s",dir);
    _snwprintf(j->save,MAX_PATH*2,L"%s",g_save_dir);
    j->raw=SendMessageW(hChkRaw,BM_GETCHECK,0,0)==BST_CHECKED;
    g_busy=1; g_uploaded=0;
    set_status("جارٍ استخراج النصوص من لعبتك على جهازك…\r\nقد يأخذ وقتًا بحسب حجم اللعبة. لا تغلق النافذة، ولن تُعدَّل أي ملفات في اللعبة.");
    update_ui_state(hwnd);
    SetTimer(hwnd,1,90,NULL);
    HANDLE th=CreateThread(NULL,0,extract_thread,j,0,NULL);
    if(th) CloseHandle(th);
    else{ /* رجوع آمن للعمل المباشر إن تعذر الخيط */
        j->ok=do_extract(j->dir,j->save,j->raw,&j->res);
        PostMessageW(hwnd,WM_APP_EXTRACT_DONE,0,(LPARAM)j);
    }
}
static void extract_done(HWND hwnd,ExtractJob* j){
    KillTimer(hwnd,1);
    g_busy=0;
    if(!j->ok){
        set_status("تعذّر إنشاء مجلد الناتج في مكان الحفظ المختار.\r\n"
                   "وش تسوي؟ اختر مكان حفظ آخر فيه مساحة وصلاحية كتابة (مثل سطح المكتب)، ثم جرّب مرة ثانية. لم تُعدَّل ملفات لعبتك.");
        update_ui_state(hwnd);
        free(j);
        return;
    }
    ExtractResult res=j->res;
    wcscpy(g_last_out,res.out_folder);
    g_last_res=res; g_has_res=1;
    char* out_u8=wu8(res.out_folder);
    char msg[2600];
    if(!strcmp(res.mode,"smart"))
        snprintf(msg,sizeof(msg),
            "تم! استخرجنا نصوص لعبتك بالوضع الذكي (نصوص فقط).\r\n"
            "المحرك: %s | مصطلحات I2: %d | TextAssets: %d | مداخل XML: %d | حجم الناتج قبل الضغط: %.2f ميجا%s\r\n"
            "مجلد الناتج:\r\n%s\r\n"
            "داخله %d جزء ZIP محلي كامل. %s لم يُعدَّل أي ملف في اللعبة.",
            res.engine,res.i2_terms,res.textassets,res.xml_entries,
            res.bytes_included/1048576.0,
            res.skipped_bundles?" | حزم لم تُحلَّل موثقة في التقرير":"",
            out_u8,res.parts,
            res.upload_ready?"الخطوة الجاية: اضغط «معاينة ورفع النصوص لعرّبها» لترى ما سيُرفع وتوافق بنفسك.":res.upload_reason);
    else
        snprintf(msg,sizeof(msg),
            "تم! استخرجنا ملفات لعبتك بالوضع الخام.\r\n"
            "المحرك: %s | ملفات مجرودة: %d | ملفات مستخرجة: %d (%.2f ميجا)\r\n%s%s"
            "مجلد الناتج:\r\n%s\r\n"
            "داخله %d جزء ZIP محلي. %s لم يُعدَّل أي ملف في اللعبة.",
            res.engine,res.total_files,res.files_included,
            res.bytes_included/1048576.0,
            res.fallback_reason[0]?res.fallback_reason:"",res.fallback_reason[0]?"\r\n":"",
            out_u8,res.parts,
            res.upload_ready?"الخطوة الجاية: اضغط «معاينة ورفع النصوص لعرّبها» لترى ما سيُرفع وتوافق بنفسك.":res.upload_reason);
    set_status(msg);
    free(out_u8);
    free(j);
    update_ui_state(hwnd);
    if(g_last_res.upload_ready) SetFocus(hBtnUpload);
}

typedef struct { HWND hwnd; ExtractResult res; int ok; char msg[4096]; } UploadJob;
static DWORD WINAPI upload_thread(LPVOID p){
    UploadJob* j=(UploadJob*)p;
    j->ok=do_upload(&j->res,j->msg,sizeof(j->msg));
    PostMessageW(j->hwnd,WM_APP_UPLOAD_DONE,0,(LPARAM)j);
    return 0;
}
static void on_upload(HWND hwnd){
    if(g_busy) return;
    if(!g_has_res||!g_last_res.upload_ready){
        set_status(g_has_res&&g_last_res.upload_reason[0]?g_last_res.upload_reason:
                   "استخرج نصوص لعبة أولًا، وبعدها تقدر تعاين الحزمة وترفعها لعرّبها.");
        return;
    }
    char endpoint[1024]; upload_endpoint(endpoint,sizeof(endpoint));
    char preview[6144];
    snprintf(preview,sizeof(preview),
        "معاينة الرفع — لن يُرسل شيء إلا بموافقتك:\r\n\r\n"
        "اللعبة: %s\r\nالمحرك: %s\r\nنصوص لغة المصدر: %d\r\n"
        "حجم الحزمة المضغوطة: %.2f ميجا (الحد 10 ميجا)\r\n"
        "ملفات خام مستبعدة من الرفع: %d\r\nالوجهة: %s\r\n\r\n"
        "الملفات التي ستُرفع:\r\n%s\r\n"
        "لا ملفات لعبة ولا تنفيذيات ولا مسارات شخصية. النصوص خاصة بطابور عرّبها ولا تُنشر.\r\n\r\n"
        "أرفع الحزمة الآن؟",
        g_last_res.game_name,g_last_res.engine,g_last_res.upload_text_count,
        g_last_res.upload_bytes/1048576.0,g_last_res.excluded_raw,endpoint,
        g_last_res.upload_file_list);
    wchar_t* wp=u8w(preview);
    wchar_t* wt=u8w("معاينة رفع النصوص لعرّبها");
    int answer=MessageBoxW(hwnd,wp,wt,MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2);
    free(wp); free(wt);
    if(answer!=IDYES){
        set_status("أُلغي الرفع، وما أُرسل شيء.\r\nحزمة النصوص باقية محليًا في مجلد الناتج، وتقدر ترفعها متى ما قررت.");
        return;
    }
    UploadJob* j=calloc(1,sizeof(UploadJob));
    j->hwnd=hwnd; j->res=g_last_res;
    g_busy=1;
    set_status("جارٍ رفع حزمة النصوص إلى عرّبها…\r\nانتظر حتى يصلك رقم الطلب ورمز الإيصال.");
    update_ui_state(hwnd);
    SetTimer(hwnd,1,90,NULL);
    HANDLE th=CreateThread(NULL,0,upload_thread,j,0,NULL);
    if(th) CloseHandle(th);
    else{
        j->ok=do_upload(&j->res,j->msg,sizeof(j->msg));
        PostMessageW(hwnd,WM_APP_UPLOAD_DONE,0,(LPARAM)j);
    }
}
static void upload_done(HWND hwnd,UploadJob* j){
    KillTimer(hwnd,1);
    g_busy=0;
    if(j->ok) g_uploaded=1;
    set_status(j->msg);
    free(j);
    update_ui_state(hwnd);
}

static int choose_folder(HWND hwnd,const char* title_utf8,wchar_t* out){
    BROWSEINFOW bi={0};
    wchar_t* title=u8w(title_utf8);
    bi.hwndOwner=hwnd; bi.lpszTitle=title;
    bi.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl=SHBrowseForFolderW(&bi);
    free(title);
    if(!pidl) return 0;
    SHGetPathFromIDListW(pidl,out);
    CoTaskMemFree(pidl);
    return out[0]!=0;
}
static void on_browse(HWND hwnd){
    if(g_busy) return;
    wchar_t chosen[MAX_PATH*2]={0};
    if(choose_folder(hwnd,"اختر مجلد اللعبة المثبتة",chosen)){
        wcscpy(g_manual,chosen);
        SendMessageW(hList,LB_SETCURSEL,(WPARAM)-1,0);
        char* p=wu8(g_manual);
        char msg[1400];
        snprintf(msg,sizeof(msg),
            "اخترت مجلد لعبة يدويًا:\r\n%s\r\nالخطوة الجاية: اضغط «استخراج النصوص».",p);
        set_status(msg); free(p);
        update_ui_state(hwnd);
        SetFocus(hBtnExtract);
    }
}
static void on_browse_save(HWND hwnd){
    if(g_busy) return;
    wchar_t chosen[MAX_PATH*2]={0};
    if(choose_folder(hwnd,"اختر مكان حفظ مجلد الناتج",chosen)){
        wcscpy(g_save_dir,chosen);
        SetWindowTextW(hSaveDir,g_save_dir);
        char* p=wu8(g_save_dir);
        char msg[1400];
        snprintf(msg,sizeof(msg),
            "مكان الحفظ صار:\r\n%s\r\nسيُنشأ داخله مجلد واحد Arabha-Extract-<اللعبة> يحوي كل الأجزاء.",p);
        set_status(msg); free(p);
    }
}
static void on_open(void){
    if(!g_last_out[0]) return;
    INT_PTR r=(INT_PTR)ShellExecuteW(NULL,L"open",g_last_out,NULL,NULL,SW_SHOWNORMAL);
    if(r<=32)
        set_status("تعذّر فتح مجلد الناتج من هنا.\r\nوش تسوي؟ اضغط «نسخ مسار المجلد» والصق المسار في مستكشف ويندوز.");
}
static void on_copy(HWND hwnd){
    if(!g_last_out[0]) return;
    int done=0;
    if(OpenClipboard(hwnd)){
        EmptyClipboard();
        size_t n=(wcslen(g_last_out)+1)*sizeof(wchar_t);
        HGLOBAL mem=GlobalAlloc(GMEM_MOVEABLE,n);
        if(mem){
            memcpy(GlobalLock(mem),g_last_out,n);
            GlobalUnlock(mem);
            done=SetClipboardData(CF_UNICODETEXT,mem)!=NULL;
        }
        CloseClipboard();
    }
    set_status(done?"نُسخ مسار مجلد الناتج. الصقه في مستكشف ويندوز أو أينما تريد.":
                    "تعذّر النسخ للحافظة الحين. جرّب مرة ثانية، أو افتح مجلد الناتج مباشرة.");
}

/* ---------- تخطيط ورسم ---------- */
static void move(HWND c,int x,int y,int w,int h){ MoveWindow(c,x,y,w,h,TRUE); }
static void layout(HWND hwnd){
    RECT rc; GetClientRect(hwnd,&rc);
    int W=rc.right, H=rc.bottom;
    int cw=W-S(48); if(cw>S(980)) cw=S(980);
    int m=(W-cw)/2;
    int y=S(16);
    /* علامة الهوية يمينًا (بداية RTL) والعنوان بجانبها */
    int brand=S(52);
    SetRect(&rBrand,m+cw-brand,y,m+cw,y+brand);
    move(hTitle,m,y-S(6),cw-brand-S(14),S(48));
    move(hSubtitle,m,y+S(40),cw-brand-S(14),S(26));
    y+=brand+S(14);
    int gap=S(10), sw=(cw-2*gap)/3;
    for(int i=0;i<3;i++){
        /* الخطوة ١ أقصى اليمين */
        int x=m+cw-(i+1)*sw-i*gap;
        SetRect(&rSteps[i],x,y,x+sw,y+S(40));
    }
    y+=S(40)+S(8);
    SetRect(&rProgress,m,y,m+cw,y+S(5));
    y+=S(5)+S(14);
    int card2h=S(172), card3h=S(220), status_label=S(34), footer=S(26);
    int fixed=card2h+card3h+status_label+footer+3*S(12)+S(14);
    int flex=H-y-fixed;
    int card1h=flex*72/100; if(card1h<S(240)) card1h=S(240); if(card1h>S(540)) card1h=S(540);
    int statush=flex-card1h; if(statush<S(100)) statush=S(100); if(statush>S(190)) statush=S(190);
    SetRect(&rCard1,m,y,m+cw,y+card1h);
    int p=S(16);
    move(hCard1Head,m+p,y+S(10),cw-2*p-S(170),S(36));
    move(hCount,m+p,y+S(12),S(160),S(24));
    int searchw=cw-2*p-S(64);
    move(hSearchLabel,m+cw-p-S(56),y+S(52),S(56),S(30));
    move(hSearch,m+p,y+S(48),searchw,S(40));
    int list_y=y+S(98), btn_h=S(44);
    int list_h=card1h-S(98)-btn_h-S(24);
    if(list_h<S(48)) list_h=S(48);
    move(hList,m+p,list_y,cw-2*p,list_h);
    move(hEmpty,m+p,list_y+list_h/2-S(14),cw-2*p,S(28));
    int by=y+card1h-btn_h-S(12);
    int bw1=S(224), bw2=S(248);
    move(hBtnBrowse,m+cw-p-bw2,by,bw2,btn_h);
    move(hBtnRefresh,m+cw-p-bw2-S(10)-bw1,by,bw1,btn_h);
    y+=card1h+S(12);
    SetRect(&rCard2,m,y,m+cw,y+card2h);
    move(hCard2Head,m+p,y+S(8),cw-2*p,S(36));
    move(hSaveLabel,m+p,y+S(46),cw-2*p,S(28));
    int save_btn=S(204);
    move(hBtnSave,m+p,y+S(78),save_btn,S(42));
    move(hSaveDir,m+p+save_btn+S(10),y+S(78),cw-2*p-save_btn-S(10),S(42));
    int extract_w=S(250);
    move(hBtnExtract,m+cw-p-extract_w,y+card2h-S(56),extract_w,S(46));
    move(hChkRaw,m+p,y+card2h-S(50),cw-2*p-extract_w-S(16),S(38));
    y+=card2h+S(12);
    SetRect(&rCard3,m,y,m+cw,y+card3h);
    move(hCard3Head,m+p,y+S(8),cw-2*p,S(36));
    move(hPrivacy,m+p,y+S(48),cw-2*p,S(72));
    int up_w=S(308), sec_w=S(194);
    int uy=y+S(128);
    move(hBtnUpload,m+cw-p-up_w,uy,up_w,S(46));
    move(hBtnOpen,m+cw-p-up_w-S(10)-sec_w,uy,sec_w,S(46));
    move(hBtnCopy,m+cw-p-up_w-S(10)-sec_w-S(10)-sec_w,uy,sec_w,S(46));
    move(hUploadHint,m+p,y+card3h-S(34),cw-2*p-S(10),S(30));
    y+=card3h+S(12);
    move(hStatusLabel,m,y,cw,status_label);
    y+=status_label;
    move(hStatus,m,y,cw,statush);
    y+=statush+S(6);
    move(hFooter,m,y,cw,footer);
    InvalidateRect(hwnd,NULL,TRUE);
}
static void apply_fonts(void){
    if(fTitle) DeleteObject(fTitle);
    if(fSub) DeleteObject(fSub);
    if(fHead) DeleteObject(fHead);
    if(fBody) DeleteObject(fBody);
    if(fSmall) DeleteObject(fSmall);
    if(fBtn) DeleteObject(fBtn);
    if(fBtnBig) DeleteObject(fBtnBig);
    if(fList) DeleteObject(fList);
    if(fStep) DeleteObject(fStep);
    fTitle=make_font(30,1); fSub=make_font(16,0); fHead=make_font(20,1);
    fBody=make_font(17,0); fSmall=make_font(15,0); fBtn=make_font(17,1);
    fBtnBig=make_font(19,1); fList=make_font(22,1); fStep=make_font(17,1);
    struct { HWND c; HFONT f; } map[]={
        {hTitle,fTitle},{hSubtitle,fSub},{hCard1Head,fHead},{hCount,fSmall},
        {hSearchLabel,fBody},{hSearch,fBody},{hList,fList},{hEmpty,fBody},{hBtnBrowse,fBtn},
        {hBtnRefresh,fBtn},{hCard2Head,fHead},{hSaveLabel,fBody},
        {hSaveDir,fSmall},{hBtnSave,fBtn},{hChkRaw,fBody},{hBtnExtract,fBtnBig},
        {hCard3Head,fHead},{hPrivacy,fBody},{hBtnUpload,fBtnBig},
        {hBtnOpen,fBtn},{hBtnCopy,fBtn},{hUploadHint,fSmall},
        {hStatusLabel,fHead},{hStatus,fBody},{hFooter,fSmall},
    };
    for(size_t i=0;i<sizeof(map)/sizeof(map[0]);i++)
        if(map[i].c) SendMessageW(map[i].c,WM_SETFONT,(WPARAM)map[i].f,TRUE);
    if(hList) SendMessageW(hList,LB_SETITEMHEIGHT,0,S(74));
}
static void round_rect(HDC dc,RECT r,int rad,COLORREF fill,COLORREF border){
    HBRUSH b=CreateSolidBrush(fill);
    HPEN pen=CreatePen(PS_SOLID,1,border);
    HGDIOBJ ob=SelectObject(dc,b), op=SelectObject(dc,pen);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,rad,rad);
    SelectObject(dc,ob); SelectObject(dc,op);
    DeleteObject(b); DeleteObject(pen);
}
static void draw_text(HDC dc,const char* utf8,RECT r,HFONT f,COLORREF col,UINT flags){
    wchar_t* w=u8w(utf8);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,col);
    SelectObject(dc,f);
    DrawTextW(dc,w,-1,&r,flags|DT_RTLREADING);
    free(w);
}
static void paint(HWND hwnd){
    PAINTSTRUCT ps;
    HDC dc=BeginPaint(hwnd,&ps);
    RECT rc; GetClientRect(hwnd,&rc);
    FillRect(dc,&rc,brBg);
    /* علامة عرّبها: مربع نحاسي بحرف ع */
    round_rect(dc,rBrand,S(14),COL_COPPER_D,COL_COPPER_D);
    draw_text(dc,"ع",rBrand,fTitle,COL_CREAM,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    /* بطاقات الخطوات */
    round_rect(dc,rCard1,S(16),COL_CARD,COL_BORDER);
    round_rect(dc,rCard2,S(16),COL_CARD,COL_BORDER);
    round_rect(dc,rCard3,S(16),COL_CARD,COL_BORDER);
    /* حبوب الخطوات */
    static const char* steps[3]={"اختر اللعبة","استخرج النصوص","عاين وارفع"};
    static const char* nums[3]={"١","٢","٣"};
    int cur=current_step();
    for(int i=0;i<3;i++){
        RECT r=rSteps[i];
        int active=(i+1==cur), done=(i+1<cur)||g_uploaded;
        round_rect(dc,r,S(20),active?COL_COPPER:COL_CARD2,active?COL_COPPER:COL_BORDER);
        int d=S(26);
        RECT circ={r.right-S(8)-d,r.top+(r.bottom-r.top-d)/2,r.right-S(8),r.top+(r.bottom-r.top+d)/2};
        HBRUSH b=CreateSolidBrush(active?COL_ON_COPPER:(done?COL_COPPER_D:COL_BORDER));
        HPEN pen=CreatePen(PS_SOLID,1,active?COL_ON_COPPER:(done?COL_COPPER_D:COL_BORDER));
        HGDIOBJ ob=SelectObject(dc,b), op=SelectObject(dc,pen);
        Ellipse(dc,circ.left,circ.top,circ.right,circ.bottom);
        SelectObject(dc,ob); SelectObject(dc,op);
        DeleteObject(b); DeleteObject(pen);
        draw_text(dc,nums[i],circ,fStep,active?COL_COPPER:COL_CREAM,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        RECT tr={r.left+S(10),r.top,r.right-d-S(16),r.bottom};
        draw_text(dc,steps[i],tr,fStep,active?COL_ON_COPPER:(done?COL_COPPER:COL_MUTED),
                  DT_RIGHT|DT_VCENTER|DT_SINGLELINE);
    }
    /* شريط تقدم الرحلة، ويتحرك أثناء العمل */
    round_rect(dc,rProgress,S(5),COL_CARD2,COL_CARD2);
    int pw=rProgress.right-rProgress.left;
    int fillw=pw*cur/3;
    if(g_uploaded) fillw=pw;
    RECT fr={rProgress.right-fillw,rProgress.top,rProgress.right,rProgress.bottom};
    if(fillw>S(6)) round_rect(dc,fr,S(5),COL_COPPER,COL_COPPER);
    if(g_busy){
        int seg=pw/5;
        int off=(int)((GetTickCount()/6)%(DWORD)(pw+seg))-seg;
        RECT sr={rProgress.left+off,rProgress.top,rProgress.left+off+seg,rProgress.bottom};
        if(sr.left<rProgress.left) sr.left=rProgress.left;
        if(sr.right>rProgress.right) sr.right=rProgress.right;
        if(sr.right>sr.left) round_rect(dc,sr,S(5),COL_CREAM,COL_CREAM);
    }
    EndPaint(hwnd,&ps);
}
static void draw_button(const DRAWITEMSTRUCT* d){
    HWND c=d->hwndItem;
    int primary=btn_primary(c);
    int disabled=(d->itemState&ODS_DISABLED)!=0;
    int pressed=(d->itemState&ODS_SELECTED)!=0;
    int hover=(int)GetWindowLongPtrW(c,GWLP_USERDATA)!=0;
    COLORREF fill,border,text;
    if(disabled){ fill=COL_CARD2; border=COL_BORDER; text=COL_FAINT; }
    else if(primary){ fill=pressed?COL_COPPER_D:(hover?RGB(226,178,122):COL_COPPER); border=fill; text=COL_ON_COPPER; }
    else{ fill=pressed?COL_SEL:(hover?RGB(46,38,31):COL_CARD2); border=hover?COL_COPPER_D:COL_BORDER; text=COL_CREAM; }
    /* خلفية البطاقة حول الزوايا */
    FillRect(d->hDC,&d->rcItem,brCard);
    RECT r=d->rcItem;
    if(pressed){ r.top+=1; r.bottom+=1; }
    round_rect(d->hDC,r,S(12),fill,border);
    wchar_t textbuf[128]={0};
    GetWindowTextW(c,textbuf,128);
    SetBkMode(d->hDC,TRANSPARENT);
    SetTextColor(d->hDC,text);
    SelectObject(d->hDC,(c==hBtnExtract||c==hBtnUpload)?fBtnBig:fBtn);
    RECT tr=r; tr.left+=S(8); tr.right-=S(8);
    DrawTextW(d->hDC,textbuf,-1,&tr,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_RTLREADING|DT_END_ELLIPSIS);
    if(d->itemState&ODS_FOCUS){
        RECT fr=r; InflateRect(&fr,-S(4),-S(4));
        HPEN pen=CreatePen(PS_DOT,1,primary?COL_ON_COPPER:COL_COPPER);
        HGDIOBJ op=SelectObject(d->hDC,pen);
        SelectObject(d->hDC,GetStockObject(NULL_BRUSH));
        RoundRect(d->hDC,fr.left,fr.top,fr.right,fr.bottom,S(9),S(9));
        SelectObject(d->hDC,op); DeleteObject(pen);
    }
}
static void draw_list_item(const DRAWITEMSTRUCT* d){
    if(d->itemID==(UINT)-1) return;
    int selected=(d->itemState&ODS_SELECTED)!=0;
    FillRect(d->hDC,&d->rcItem,selected?brSel:brCard2);
    if(selected){
        RECT bar={d->rcItem.right-S(4),d->rcItem.top,d->rcItem.right,d->rcItem.bottom};
        HBRUSH b=CreateSolidBrush(COL_COPPER);
        FillRect(d->hDC,&bar,b); DeleteObject(b);
    }
    wchar_t name[512]={0};
    SendMessageW(d->hwndItem,LB_GETTEXT,d->itemID,(LPARAM)name);
    int gi=(int)SendMessageW(d->hwndItem,LB_GETITEMDATA,d->itemID,0);
    int icon_d=S(54);
    if(gi>=0&&gi<g_ngames){
        HICON ic=game_icon(&g_games[gi]);
        int ix=d->rcItem.right-S(14)-icon_d;
        int iy=d->rcItem.top+(d->rcItem.bottom-d->rcItem.top-icon_d)/2;
        if(ic) DrawIconEx(d->hDC,ix,iy,ic,icon_d,icon_d,0,NULL,DI_NORMAL);
        else{
            RECT ir={ix,iy,ix+icon_d,iy+icon_d};
            round_rect(d->hDC,ir,S(10),COL_CARD,COL_BORDER);
            draw_text(d->hDC,"ع",ir,fList,COL_COPPER,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        }
    }
    SetBkMode(d->hDC,TRANSPARENT);
    SetTextColor(d->hDC,selected?COL_CREAM:RGB(222,210,194));
    SelectObject(d->hDC,fList);
    RECT tr=d->rcItem; tr.left+=S(14); tr.right-=S(82);
    DrawTextW(d->hDC,name,-1,&tr,DT_RIGHT|DT_VCENTER|DT_SINGLELINE|DT_RTLREADING|DT_END_ELLIPSIS);
    if(d->itemState&ODS_FOCUS){
        RECT fr=d->rcItem; InflateRect(&fr,-2,-2);
        DrawFocusRect(d->hDC,&fr);
    }
}

static LRESULT CALLBACK EditProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    WNDPROC old=(WNDPROC)GetPropW(hwnd,L"ArabhaOldProc");
    if(msg==WM_ERASEBKGND){
        RECT rc; GetClientRect(hwnd,&rc);
        FillRect((HDC)wp,&rc,brCard2);
        return 1;
    }
    return CallWindowProcW(old,hwnd,msg,wp,lp);
}
static void subclass_edit(HWND c){
    SetPropW(c,L"ArabhaOldProc",
        (HANDLE)(WNDPROC)SetWindowLongPtrW(c,GWLP_WNDPROC,(LONG_PTR)EditProc));
}
static LRESULT CALLBACK SearchProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    WNDPROC old=(WNDPROC)GetPropW(hwnd,L"ArabhaOldProc");
    if(msg==WM_KEYDOWN&&wp==VK_RETURN){
        if(SendMessageW(hList,LB_GETCOUNT,0,0)>0){
            SendMessageW(hList,LB_SETCURSEL,0,0);
            SendMessageW(GetParent(hwnd),WM_COMMAND,MAKEWPARAM(ID_LIST,LBN_SELCHANGE),(LPARAM)hList);
        }
        SetFocus(hList);
        return 0;
    }
    if(msg==WM_KEYDOWN&&wp==VK_ESCAPE){
        SetWindowTextW(hwnd,L"");
        return 0;
    }
    return CallWindowProcW(old,hwnd,msg,wp,lp);
}


/* ---------- تحديث تلقائي ---------- */
#define ARABHA_VERSION "6.7"
static int http_get(const wchar_t* path, unsigned char** out, size_t* outlen){
    *out=NULL; *outlen=0;
    HINTERNET ses=WinHttpOpen(L"ArabhaExtractor/6.7",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!ses) return 0;
    HINTERNET con=WinHttpConnect(ses,L"arabha-upload.bkscb7.workers.dev",INTERNET_DEFAULT_HTTPS_PORT,0);
    HINTERNET req=con?WinHttpOpenRequest(con,L"GET",path,NULL,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE):NULL;
    int ok=0;
    if(req){
        WinHttpSetTimeouts(req,10000,10000,30000,30000);
        if(WinHttpSendRequest(req,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)&&WinHttpReceiveResponse(req,NULL)){
            DWORD code=0, sz=sizeof(code);
            WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&code,&sz,WINHTTP_NO_HEADER_INDEX);
            if(code==200){
                size_t cap=1<<20, len=0; unsigned char* buf=malloc(cap);
                DWORD got=0;
                while(WinHttpReadData(req,buf+len,(DWORD)(cap-len),&got)&&got>0){
                    len+=got;
                    if(cap-len<65536){ cap*=2; buf=realloc(buf,cap); }
                }
                *out=buf; *outlen=len; ok=1;
            }
        }
    }
    if(req) WinHttpCloseHandle(req);
    if(con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}
static DWORD WINAPI update_thread(LPVOID arg){
    HWND hwnd=(HWND)arg;
    unsigned char* data=NULL; size_t len=0;
    if(!http_get(L"/v1/extractor/version",&data,&len)) return 0;
    char* txt=malloc(len+1); memcpy(txt,data,len); txt[len]=0; free(data);
    char ver[32]={0}; long size=0;
    char* p=strstr(txt,"\"version\"");
    if(p){ p=strchr(p+9,'"'); if(p){ p++; size_t j=0; while(p[j]&&p[j]!='"'&&j<31){ver[j]=p[j];j++;} ver[j]=0; } }
    p=strstr(txt,"\"size\""); if(p) size=strtol(strchr(p,':')+1,NULL,10);
    free(txt);
    if(!ver[0]||!strcmp(ver,ARABHA_VERSION)) return 0;
    double cur=atof(ARABHA_VERSION), nw=atof(ver);
    if(nw<=cur) return 0;
    char msg[512];
    snprintf(msg,sizeof(msg),"فيه إصدار جديد من مستخرج عرّبها: %s (عندك %s).\r\nأحدّثه لك الحين تلقائيًا؟",ver,ARABHA_VERSION);
    wchar_t* wm=u8w(msg); wchar_t* wt=u8w("تحديث مستخرج عرّبها");
    int ans=MessageBoxW(hwnd,wm,wt,MB_YESNO|MB_ICONINFORMATION);
    free(wm); free(wt);
    if(ans!=IDYES) return 0;
    unsigned char* exe=NULL; size_t elen=0;
    if(!http_get(L"/v1/extractor/download",&exe,&elen)||(size>0&&(long)elen!=size)){
        wchar_t* m2=u8w("تعذّر تنزيل التحديث. جرّب لاحقًا، ونسختك الحالية شغالة كما هي.");
        MessageBoxW(hwnd,m2,wt=u8w("تحديث مستخرج عرّبها"),MB_OK|MB_ICONWARNING); free(m2); free(wt);
        free(exe); return 0;
    }
    wchar_t self[MAX_PATH*2]={0}; GetModuleFileNameW(NULL,self,MAX_PATH*2);
    wchar_t newpath[MAX_PATH*2]; _snwprintf(newpath,MAX_PATH*2,L"%s.new",self);
    FILE* f=_wfopen(newpath,L"wb");
    if(!f){ free(exe); return 0; }
    fwrite(exe,1,elen,f); fclose(f); free(exe);
    wchar_t bat[MAX_PATH*2]; _snwprintf(bat,MAX_PATH*2,L"%s.update.bat",self);
    FILE* bf=_wfopen(bat,L"wb");
    if(!bf) return 0;
    char* selfu=wu8(self); char* newu=wu8(newpath);
    fprintf(bf,"@echo off\r\n:wait\r\nmove /y \"%s\" \"%s\" >nul 2>&1\r\nif errorlevel 1 (timeout /t 1 /nobreak >nul & goto wait)\r\nstart \"\" \"%s\"\r\ndel \"%%~f0\"\r\n",newu,selfu,selfu);
    fclose(bf); free(selfu); free(newu);
    ShellExecuteW(NULL,L"open",bat,NULL,NULL,SW_HIDE);
    PostMessageW(hwnd,WM_CLOSE,0,0);
    return 0;
}

static LRESULT CALLBACK WndProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_CREATE:{
        brBg=CreateSolidBrush(COL_BG);
        brCard=CreateSolidBrush(COL_CARD);
        brCard2=CreateSolidBrush(COL_CARD2);
        brSel=CreateSolidBrush(COL_SEL);
        hTitle=add_label(hwnd,"مستخرج عرّبها",SS_RIGHT);
        hSubtitle=add_label(hwnd,"استخرج نصوص لعبتك من جهازك وأرسلها لعرّبها، ونرجعها لك معرّبة.",SS_RIGHT|SS_ENDELLIPSIS);
        hCard1Head=add_label(hwnd,"١ · اختر اللعبة اللي تبي تعريبها",SS_RIGHT);
        hCount=add_label(hwnd,"",SS_LEFT);
        hSearchLabel=add_label(hwnd,"ابحث:",SS_RIGHT);
        hSearch=CreateWindowExW(WS_EX_RTLREADING|WS_EX_RIGHT,L"EDIT",L"",
            WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_BORDER|ES_AUTOHSCROLL|ES_RIGHT,
            0,0,10,10,hwnd,(HMENU)ID_SEARCH,NULL,NULL);
        { wchar_t* cue=u8w("ابحث عن لعبة…  (Ctrl+F)");
          SendMessageW(hSearch,EM_SETCUEBANNER,TRUE,(LPARAM)cue); free(cue); }
        SetPropW(hSearch,L"ArabhaOldProc",
            (HANDLE)(WNDPROC)SetWindowLongPtrW(hSearch,GWLP_WNDPROC,(LONG_PTR)SearchProc));
        hList=CreateWindowExW(WS_EX_RTLREADING,L"LISTBOX",L"",
            WS_CHILD|WS_VISIBLE|WS_TABSTOP|WS_BORDER|WS_VSCROLL|
            LBS_NOTIFY|LBS_OWNERDRAWFIXED|LBS_HASSTRINGS|LBS_NOINTEGRALHEIGHT,
            0,0,10,10,hwnd,(HMENU)ID_LIST,NULL,NULL);
        hEmpty=add_label(hwnd,"لا ألعاب مطابقة. جرّب كلمة بحث ثانية، أو اختر مجلد لعبة يدويًا.",SS_CENTER|SS_CENTERIMAGE);
        hBtnBrowse=add_button(hwnd,"اختيار مجلد لعبة يدويًا",ID_BROWSE,0);
        hBtnRefresh=add_button(hwnd,"تحديث قائمة Steam",ID_REFRESH,0);
        hCard2Head=add_label(hwnd,"٢ · استخرج النصوص على جهازك",SS_RIGHT);
        hSaveLabel=add_label(hwnd,"مكان الحفظ (يُنشأ داخله مجلد الناتج):",SS_RIGHT);
        SHGetFolderPathW(NULL,CSIDL_DESKTOPDIRECTORY,NULL,0,g_save_dir);
        hSaveDir=CreateWindowExW(0,L"EDIT",g_save_dir,
            WS_CHILD|WS_VISIBLE|WS_BORDER|ES_READONLY|ES_AUTOHSCROLL|ES_LEFT,
            0,0,10,10,hwnd,NULL,NULL,NULL);
        hBtnSave=add_button(hwnd,"تغيير مكان الحفظ",ID_BROWSE_SAVE,0);
        { wchar_t* t=u8w("استخراج خام كامل (للحالات الخاصة فقط)");
          hChkRaw=CreateWindowExW(WS_EX_RTLREADING,L"BUTTON",t,
              WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_AUTOCHECKBOX,
              0,0,10,10,hwnd,(HMENU)ID_RAW,NULL,NULL);
          free(t); }
        hBtnExtract=add_button(hwnd,"استخراج النصوص",ID_EXTRACT,1);
        hCard3Head=add_label(hwnd,"٣ · عاين وارفع لعرّبها بموافقتك",SS_RIGHT);
        hPrivacy=add_label(hwnd,
            "خصوصيتك محفوظة: نصوص اللعبة فقط، بلا ملفات لعبة وبلا مسارات شخصية.\r\nولا يُرفع شيء إلا بعد معاينتك وموافقتك، والنصوص خاصة بطابور عرّبها ولا تُنشر.",
            SS_RIGHT);
        hBtnUpload=add_button(hwnd,"معاينة ورفع النصوص لعرّبها",ID_UPLOAD,1);
        hBtnOpen=add_button(hwnd,"فتح مجلد الناتج",ID_OPEN,0);
        hBtnCopy=add_button(hwnd,"نسخ المسار",ID_COPY,0);
        hUploadHint=add_label(hwnd,"",SS_RIGHT);
        hStatusLabel=add_label(hwnd,"وش صار؟",SS_RIGHT);
        hStatus=CreateWindowExW(0,L"EDIT",L"",
            WS_CHILD|WS_VISIBLE|WS_BORDER|ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL,
            0,0,10,10,hwnd,NULL,NULL,NULL);
        hFooter=add_label(hwnd,
            "مجاني للجميع · بلا حساب وبلا إعلانات · Ctrl+F بحث · Ctrl+E استخراج · Ctrl+U رفع",
            SS_CENTER|SS_ENDELLIPSIS);
        subclass_edit(hStatus); subclass_edit(hSaveDir);
        SendMessageW(hStatus,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELONG(S(10),S(10)));
        SendMessageW(hSearch,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELONG(S(10),S(10)));
        apply_fonts();
        layout(hwnd);
        refresh_list(hwnd);
        SetFocus(hSearch);
        return 0;
    }
    case WM_SIZE:
        if(wp!=SIZE_MINIMIZED) layout(hwnd);
        return 0;
    case WM_GETMINMAXINFO:{
        MINMAXINFO* mm=(MINMAXINFO*)lp;
        mm->ptMinTrackSize.x=S(760);
        mm->ptMinTrackSize.y=S(900);
        return 0;
    }
    case WM_DPICHANGED:{
        g_dpi=HIWORD(wp);
        RECT* r=(RECT*)lp;
        SetWindowPos(hwnd,NULL,r->left,r->top,r->right-r->left,r->bottom-r->top,
                     SWP_NOZORDER|SWP_NOACTIVATE);
        apply_fonts();
        layout(hwnd);
        return 0;
    }
    case WM_PAINT: paint(hwnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_TIMER:
        InvalidateRect(hwnd,&rProgress,TRUE);
        return 0;
    case WM_SETCURSOR:
        if(g_busy){ SetCursor(LoadCursor(NULL,IDC_WAIT)); return TRUE; }
        break;
    case WM_DRAWITEM:{
        DRAWITEMSTRUCT* d=(DRAWITEMSTRUCT*)lp;
        if(d->CtlID==ID_LIST) draw_list_item(d);
        else draw_button(d);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:{
        HDC dc=(HDC)wp;
        HWND c=(HWND)lp;
        int in_card=(c==hCard1Head||c==hCount||c==hSearchLabel||c==hEmpty||
                     c==hCard2Head||c==hSaveLabel||c==hCard3Head||c==hPrivacy||c==hUploadHint);
        SetBkMode(dc,OPAQUE);
        SetBkColor(dc,in_card?COL_CARD:COL_BG);
        if(c==hTitle||c==hCard1Head||c==hCard2Head||c==hCard3Head||c==hStatusLabel)
            SetTextColor(dc,COL_CREAM);
        else if(c==hSubtitle||c==hPrivacy) SetTextColor(dc,RGB(222,208,188));
        else if(c==hUploadHint) SetTextColor(dc,RGB(232,186,128));
        else SetTextColor(dc,COL_MUTED);
        return (LRESULT)(in_card?brCard:brBg);
    }
    case WM_CTLCOLORBTN:{
        HDC dc=(HDC)wp;
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,COL_MUTED);
        return (LRESULT)brCard;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:{
        HDC dc=(HDC)wp;
        SetBkColor(dc,COL_CARD2);
        SetTextColor(dc,COL_CREAM);
        return (LRESULT)brCard2;
    }
    case WM_APP_EXTRACT_DONE:
        extract_done(hwnd,(ExtractJob*)lp);
        return 0;
    case WM_APP_UPLOAD_DONE:
        upload_done(hwnd,(UploadJob*)lp);
        return 0;
    case WM_COMMAND:
        switch(LOWORD(wp)){
        case ID_REFRESH:
            if(!g_busy){ g_manual[0]=0; refresh_list(hwnd); }
            break;
        case ID_BROWSE: on_browse(hwnd); break;
        case ID_BROWSE_SAVE: on_browse_save(hwnd); break;
        case ID_EXTRACT: on_extract(hwnd); break;
        case ID_UPLOAD: on_upload(hwnd); break;
        case ID_OPEN: on_open(); break;
        case ID_COPY: on_copy(hwnd); break;
        case ID_SEARCH:
            if(HIWORD(wp)==1){ SetFocus(hSearch); SendMessageW(hSearch,EM_SETSEL,0,-1); }
            else if(HIWORD(wp)==EN_CHANGE&&!g_busy){
                filter_list();
                update_ui_state(hwnd);
            }
            break;
        case ID_LIST:
            if(HIWORD(wp)==LBN_SELCHANGE){
                g_manual[0]=0;
                int sel=(int)SendMessageW(hList,LB_GETCURSEL,0,0);
                if(sel>=0){
                    int gi=(int)SendMessageW(hList,LB_GETITEMDATA,sel,0);
                    if(gi>=0&&gi<g_ngames){
                        char* n=wu8(g_games[gi].name);
                        char* p=wu8(g_games[gi].path);
                        char m[1500];
                        snprintf(m,sizeof(m),
                            "اخترت «%s» — الخطوة الجاية: اضغط «استخراج النصوص» (أو انقر اللعبة مرتين).\r\n%s",n,p);
                        set_status(m); free(n); free(p);
                    }
                }
                update_ui_state(hwnd);
            }else if(HIWORD(wp)==LBN_DBLCLK){
                on_extract(hwnd);
            }
            break;
        }
        return 0;
    case WM_CLOSE:
        if(g_busy){
            wchar_t* t=u8w("جارٍ العمل");
            wchar_t* m=u8w("فيه عملية جارية الحين. انتظر حتى تنتهي، بعدها تقدر تغلق النافذة بأمان.");
            MessageBoxW(hwnd,m,t,MB_OK|MB_ICONINFORMATION);
            free(t); free(m);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

int WINAPI wWinMain(HINSTANCE hi,HINSTANCE prev,LPWSTR cmd,int show){
    (void)prev; (void)cmd;
    /* وضع سطر أوامر للاختبار: --extract "مجلد اللعبة" "مكان الحفظ" [--raw] [--upload]
       --upload موافقة صريحة في وضع الاختبار فقط؛ الواجهة تطلب معاينة وموافقة دائمًا */
    int argc; LPWSTR* argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argc>=2 && !wcscmp(argv[1],L"--version")){
        printf("arabha-extractor-6.7\n");
        return 0;
    }
    if(argc>=4 && !wcscmp(argv[1],L"--extract")){
        int force_raw=0, want_upload=0;
        for(int i=4;i<argc;i++){
            if(!wcscmp(argv[i],L"--raw")) force_raw=1;
            if(!wcscmp(argv[i],L"--upload")) want_upload=1;
        }
        ExtractResult res;
        int ok=do_extract(argv[2],argv[3],force_raw,&res);
        char* out=wu8(res.out_folder);
        char* uzip=wu8(res.upload_zip);
        printf("ok=%d mode=%s engine=%s total=%d included=%d parts=%d bytes=%llu i2=%d ta=%d xml=%d skipped_bundles=%d folder=%s\n",
               ok,res.mode,res.engine,res.total_files,res.files_included,res.parts,
               res.bytes_included,res.i2_terms,res.textassets,res.xml_entries,
               res.skipped_bundles,out);
        printf("upload_ready=%d upload_texts=%d upload_files=%d upload_bytes=%llu upload_uncompressed=%llu slim_bytes=%llu all_lang_bytes=%llu excluded_raw=%d upload_zip=%s\n",
               res.upload_ready,res.upload_text_count,res.upload_files,res.upload_bytes,
               res.upload_uncompressed,res.slim_bytes,res.all_lang_bytes,res.excluded_raw,uzip);
        if(res.fallback_reason[0]) printf("fallback=%s\n",res.fallback_reason);
        if(res.upload_reason[0]) printf("upload_reason=%s\n",res.upload_reason);
        if(want_upload){
            char msg[4096];
            int uploaded=do_upload(&res,msg,sizeof(msg));
            printf("uploaded=%d\n%s\n",uploaded,msg);
            return (ok&&uploaded)?0:1;
        }
        return ok?0:1;
    }
    if(argc>=2 && !wcscmp(argv[1],L"--list-steam")){
        discover_steam();
        for(int i=0;i<g_ngames;i++){ char* p=wu8(g_games[i].path); printf("%s\n",p); free(p); }
        printf("count=%d\n",g_ngames);
        return 0;
    }
    /* وعي DPI: Per-Monitor V2 إن توفر، وإلا وعي النظام */
    {
        HMODULE u32=GetModuleHandleW(L"user32.dll");
        typedef BOOL (WINAPI *SetCtxFn)(HANDLE);
        typedef UINT (WINAPI *GetDpiFn)(void);
        SetCtxFn setctx=(SetCtxFn)GetProcAddress(u32,"SetProcessDpiAwarenessContext");
        if(setctx) setctx((HANDLE)(INT_PTR)-4); /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
        else SetProcessDPIAware();
        GetDpiFn getdpi=(GetDpiFn)GetProcAddress(u32,"GetDpiForSystem");
        if(getdpi) g_dpi=(int)getdpi();
        if(g_dpi<72||g_dpi>480) g_dpi=96;
    }
    CoInitialize(NULL);
    WNDCLASSW wc={0};
    wc.lpfnWndProc=WndProc; wc.hInstance=hi;
    wc.hCursor=LoadCursor(NULL,IDC_ARROW);
    wc.hIcon=LoadIcon(NULL,IDI_APPLICATION);
    wc.hbrBackground=CreateSolidBrush(COL_BG);
    wc.lpszClassName=L"ArabhaExtractor";
    RegisterClassW(&wc);
    wchar_t* title=u8w("مستخرج عرّبها — أرسل نصوص لعبتك للتعريب");
    HWND hwnd=CreateWindowExW(0,L"ArabhaExtractor",title,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,S(820),S(1040),NULL,NULL,hi,NULL);
    free(title);
    ACCEL accels[]={
        {FCONTROL|FVIRTKEY,'F',ID_SEARCH},
        {FCONTROL|FVIRTKEY,'E',ID_EXTRACT},
        {FCONTROL|FVIRTKEY,'U',ID_UPLOAD},
        {FCONTROL|FVIRTKEY,'R',ID_REFRESH},
        {FVIRTKEY,VK_F5,ID_REFRESH},
    };
    HACCEL hacc=CreateAcceleratorTableW(accels,5);
    ShowWindow(hwnd,show); UpdateWindow(hwnd);
    CreateThread(NULL,0,update_thread,hwnd,0,NULL);
    MSG m;
    while(GetMessageW(&m,NULL,0,0)){
        if(hacc&&TranslateAcceleratorW(hwnd,hacc,&m)) continue;
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    return 0;
}
