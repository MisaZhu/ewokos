#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ewoksys/fsinfo.h>
#include <quickjs.h>
#include "nsh.h"
#include "rust/layout.h"

void register_widgets(JSContext *,JSValueConst);
void widgets_window(int id, int event);
void register_desktop(JSContext *,JSValueConst);
void desktop_dispatch_begin(void);
void desktop_dispatch_end(int,bool);
void register_settings(JSContext *,JSValueConst);
void register_activity(JSContext *,JSValueConst);
void register_process(JSContext *,JSValueConst);
void register_sound(JSContext *,JSValueConst);
void register_web(JSContext *,JSValueConst);
void close_web(void);
void register_standard(JSContext *,JSValueConst,const char *);
static JSRuntime *rt;
static JSContext *ctx;
static JSValue video_info(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) {
    if(argc!=1)return JS_NULL;
    const char *src=JS_ToCString(c,argv[0]);
    if(!src)return JS_EXCEPTION;
    int dimensions[2];
    int ms=nsh_video_info(src,dimensions);
    JS_FreeCString(c,src);
    if(!ms)return JS_NULL;
    JSValue meta=JS_NewObject(c);
    JS_SetPropertyStr(c,meta,"duration",JS_NewFloat64(c,ms/1000.0));
    JS_SetPropertyStr(c,meta,"width",JS_NewInt32(c,dimensions[0]));
    JS_SetPropertyStr(c,meta,"height",JS_NewInt32(c,dimensions[1]));
    return meta;
}

static JSValue draw_video(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) {
    int v[6];
    if (argc != 6) return JS_ThrowTypeError(c,"expected video index and rectangle");
    for (int i=0; i<6; ++i) {
        if (JS_ToInt32(c,&v[i],argv[i])) return JS_EXCEPTION;
        if (i && (v[i] < -32768 || v[i] > 32767)) return JS_FALSE;
    }
    return JS_NewBool(c,nsh_video_frame(v[0],v[1],v[2],v[3],v[4],v[5]));
}

static int failed;
static int budget;
static int testing;
static const char *demo;
static int pending, passes, gallery;
void nsh_set_demo(const char *name) { gallery=1; demo=name ? name : getenv("NSH_GALLERY_DEMO"); if (!demo) demo="Switch"; }
int nsh_needs_render(void) { return pending; }


/* QuickJS polls the callback every few thousand instructions. Bound
 * user scripts and promise chains independently of the guest clock. */
static int interrupt(JSRuntime *runtime, void *opaque) {
    return --budget <= 0;
}


static JSValue native_call(JSContext *c, JSValueConst self, int argc, JSValueConst *argv, int op) {
    static const int arity[] = {29,2,1,6,5,2,0,1,4,6,1};
    if (argc != arity[op]) return JS_ThrowTypeError(c,"wrong native argument count");
    int v[29] = {0};
    int count = argc;
    if (op == 4 || op == 5 || op == 9 || op == 10) --count;
    if (op == 0) count=4;
    for (int i = 0; i < count; ++i)
        if (JS_ToInt32(c, &v[i], argv[i])) return JS_EXCEPTION;
    if (op == 3 || op == 4 || op == 8 || op == 9) {
        int fields = op == 3 ? 5 : op == 4 ? 3 : 4;
        for (int i = 0; i < fields; ++i)
            if (v[i] < -32768 || v[i] > 32767)
                return JS_ThrowRangeError(c,"drawing coordinate out of range");
    }
    if ((op == 4 && (v[2] < 1 || v[2] > 128)) ||
        (op == 5 && (v[0] < 1 || v[0] > 128)))
        return JS_ThrowRangeError(c,"invalid font size");
    switch (op) {
    case 0: {
        float sizes[25];
        for (int i=0; i<25; ++i) {
            double d;
            if (JS_ToFloat64(c,&d,argv[i+4])) return JS_EXCEPTION;
            sizes[i]=(d>=-32768 && d<=32767) ? (float)d : 0;
        }
        layout_style_t style = {v[1],v[2],v[3],
            sizes[0],sizes[1],sizes[2],sizes[3],sizes[4],sizes[5],sizes[6],sizes[7],
            sizes[8],sizes[9],sizes[10],sizes[11],sizes[12],sizes[13],sizes[14],sizes[15],
            sizes[16],sizes[17],sizes[18],sizes[19],sizes[20],sizes[21],sizes[22],sizes[23],sizes[24]};
        int id = layout_add(v[0], &style);
        if (id >= 0) return JS_NewInt32(c,id);
        break;
    }
    case 1:
        if (v[0]==0 && v[1]==0) { layout_reset(); return JS_UNDEFINED; }
        if (layout_compute(v[0],v[1]) == 0) return JS_UNDEFINED;
        break;
    case 2: {
        int b[4];
        if (layout_get(v[0],b,b+1,b+2,b+3)) break;
        JSValue a = JS_NewArray(c);
        for (int i = 0; i < 4; ++i)
            JS_SetPropertyUint32(c,a,i,JS_NewInt32(c,b[i]));
        return a;
    }
    case 3:
        nsh_rect(v[0],v[1],v[2],v[3],v[4],v[5]);
        return JS_UNDEFINED;
    case 4:
    case 9:
    case 10:
    case 5: {
        size_t len;
        const char *s = JS_ToCStringLen(c,&len,argv[count]);
        if (!s) return JS_EXCEPTION;
        if (len > (op == 9 ? 65536 : 4096)) {
            JS_FreeCString(c,s);
            return JS_ThrowRangeError(c,"text run too long");
        }
        int width = 0;
        if (op == 4) nsh_text(v[0],v[1],v[2],v[3],s);
        else if (op == 9) nsh_icon(v[0],v[1],v[2],v[3],v[4],s);
        else if (op == 10) {if (nsh_gallery_test()) printf("nsh: %s\n",s);}
        else width = nsh_width(v[0],s);
        JS_FreeCString(c,s);
        return JS_NewInt32(c,width);
    }
    case 8:
        nsh_clip(v[0],v[1],v[2],v[3]);
        return JS_UNDEFINED;
    case 6: {
        int id = signal_new();
        if (id >= 0) return JS_NewInt32(c,id);
        break;
    }
    case 7:
        if (!signal_touch(v[0])) return JS_UNDEFINED;
        break;
    }
    return JS_ThrowInternalError(c,"layout or signal operation %d failed",op);
}

/* Batch the existing Taffy ABI without creating a second style parser. */
/* The event thread owns every scene. A patch row is slot, stable key,
 * parent slot and 28 style values. Numeric records can be sent in a
 * Float64Array; scattered rows may instead share existing JS input arrays. */
static int layout_surface;

static int decode_layout_row(const double *v, layout_row_t *row) {
    if (!(v[0]>=0 && v[0]<4096 && (uint32_t)v[0]==v[0] &&
          v[1]>=1 && v[1]<=UINT32_MAX && (uint32_t)v[1]==v[1] &&
          v[2]>=-1 && v[2]<4096 && (int32_t)v[2]==v[2]))
        return 0;
    for (int i=3;i<6;i++)
        if (!(v[i]>=INT32_MIN && v[i]<=INT32_MAX && (int32_t)v[i]==v[i])) return 0;
    row->slot=(uint32_t)v[0];
    row->key=(uint32_t)v[1];
    row->parent=(int32_t)v[2];
    float sizes[25];
    for (int i=0;i<25;i++) {
        double d=v[i+6];
        sizes[i]=(d>=-32768 && d<=32767) ? (float)d : 0;
    }
    row->style=(layout_style_t){(int)v[3],(int)v[4],(int)v[5],
        sizes[0],sizes[1],sizes[2],sizes[3],sizes[4],sizes[5],sizes[6],sizes[7],
        sizes[8],sizes[9],sizes[10],sizes[11],sizes[12],sizes[13],sizes[14],sizes[15],
        sizes[16],sizes[17],sizes[18],sizes[19],sizes[20],sizes[21],sizes[22],sizes[23],sizes[24]};
    return 1;
}

static int read_layout_numbers(JSContext *c,JSValueConst src,int first,int count,double *dest,int *numeric) {
    if(first==0 && count==29 && JS_CopyNumberArray(c,src,29,dest))return 1;
    for(int j=0;j<count;j++) {
        JSValue num=JS_GetPropertyUint32(c,src,first+j);
        if(JS_IsException(num))return -1;
        if(numeric && !JS_IsNumber(num))*numeric=0;
        int status=JS_ToFloat64(c,dest+j,num);
        JS_FreeValue(c,num);
        if(status<0)return -1;
    }
    return 1;
}

static int read_layout_row(JSContext *c,JSValueConst src,int i,layout_row_t *row) {
    double v[31];
    if(read_layout_numbers(c,src,3*i,2,v,NULL)<0)return -1;
    JSValue args=JS_GetPropertyUint32(c,src,3*i+2);
    if(JS_IsException(args))return -1;
    int64_t len;
    int ok=0;
    if(JS_IsArray(args)) {
        if(JS_GetLength(c,args,&len)<0)ok=-1;
        else if(len==29)ok=read_layout_numbers(c,args,0,29,v+2,NULL);
    }
    JS_FreeValue(c,args);
    return ok==1 ? decode_layout_row(v,row) : ok;
}

static int same_layout_input(JSContext *c,JSValueConst a,JSValueConst b) {
    if(JS_IsStrictEqual(c,a,b))return 1;
    if(!JS_IsArray(b))return 0;
    int fast=JS_CompareNumberArray(c,a,b,29);
    if(fast>=0)return fast?2:0; /* 2 also certifies the numeric flag */
    int64_t n,m;
    if(JS_GetLength(c,a,&n)<0 || JS_GetLength(c,b,&m)<0)return -1;
    if(n!=29 || m!=29)return 0;
    for(int j=0;j<29;j++) {
        JSValue x=JS_GetPropertyUint32(c,a,j);
        if(JS_IsException(x))return -1;
        JSValue y=JS_GetPropertyUint32(c,b,j);
        int same=!JS_IsException(y) && JS_IsStrictEqual(c,x,y);
        JS_FreeValue(c,x);
        JS_FreeValue(c,y);
        if(!same)return JS_IsException(y)?-1:0;
    }
    return 1;
}

static JSValue native_layout_same_rows(JSContext *c,JSValueConst self,int argc,JSValueConst *args) {
    (void)self;
    int64_t n,m;
    if(argc<2 || !JS_IsArray(args[0]) || !JS_IsArray(args[1]))return JS_FALSE;
    if(JS_GetLength(c,args[0],&n)<0 || JS_GetLength(c,args[1],&m)<0)return JS_EXCEPTION;
    if(n!=m || n>4096)return JS_FALSE;
    for(int i=0;i<n;i++) {
        JSValue a=JS_GetPropertyUint32(c,args[0],i);
        if(JS_IsException(a))return JS_EXCEPTION;
        JSValue b=JS_GetPropertyUint32(c,args[1],i);
        int same=JS_IsException(b)?-1:JS_IsArray(a) && JS_IsArray(b);
        if(same>0)same=same_layout_input(c,a,b);
        JS_FreeValue(c,a);
        JS_FreeValue(c,b);
        if(same<=0)return same<0?JS_EXCEPTION:JS_FALSE;
    }
    return JS_TRUE;
}

/* Validate a retained geometry snapshot directly against the current
 * nodes. A key mismatch permits geometry reuse but never a sparse diff. */
static JSValue native_layout_match_nodes(JSContext *c,JSValueConst self,int argc,JSValueConst *args) {
    int64_t n,m;
    if(argc!=3 || !JS_IsArray(args[0]) || !JS_IsArray(args[1]))return JS_FALSE;
    if(JS_GetLength(c,args[0],&n)<0 || JS_GetLength(c,args[1],&m)<0)return JS_EXCEPTION;
    if(n!=m || n>4096)return JS_FALSE;
    int keyed=JS_IsArray(args[2]), same=1;
    JSAtom style=JS_NewAtom(c,"args"), key=JS_NewAtom(c,"layoutKey");
    if(style==JS_ATOM_NULL || key==JS_ATOM_NULL)same=-1;
    for(int i=0;same>0 && i<n;i++) {
        JSValue node=JS_GetPropertyUint32(c,args[0],i);
        if(JS_IsException(node)){same=-1;break;}
        JSValue row=JS_GetProperty(c,node,style);
        if(JS_IsException(row))same=-1;
        else {
            JSValue prior=JS_GetPropertyUint32(c,args[1],i);
            same=JS_IsException(prior)?-1:JS_IsArray(row)?same_layout_input(c,row,prior):0;
            JS_FreeValue(c,prior);
        }
        JS_FreeValue(c,row);
        if(same>0 && keyed) {
            JSValue a=JS_GetProperty(c,node,key);
            if(JS_IsException(a))same=-1;
            else {
                JSValue b=JS_GetPropertyUint32(c,args[2],i);
                if(JS_IsException(b))same=-1;
                else keyed=JS_IsStrictEqual(c,a,b);
                JS_FreeValue(c,b);
            }
            JS_FreeValue(c,a);
        }
        JS_FreeValue(c,node);
    }
    JS_FreeAtom(c,style);
    JS_FreeAtom(c,key);
    return same<0?JS_EXCEPTION:JS_NewInt32(c,!same?0:keyed?2:1);
}

/* Return 1 for a changed row, 0 for an unchanged one, -1 for an
 * exception and -2 for malformed data. Read no children for shared rows. */
static int dense_layout_row(JSContext *c,JSValueConst keys,JSValueConst inputs,
                            JSValueConst *prior,int i,layout_row_t *row,int *numeric,int known) {
    JSValue key=JS_GetPropertyUint32(c,keys,i);
    if(JS_IsException(key))return -1;
    JSValue a=JS_GetPropertyUint32(c,inputs,i);
    int status=-1;
    if(JS_IsException(a))goto done;
    if(!JS_IsNumber(key)||!JS_IsArray(a)){status=-2;goto done;}
    if(prior) {
        JSValue prev=JS_GetPropertyUint32(c,prior[0],i);
        if(JS_IsException(prev))goto done;
        int same=JS_IsStrictEqual(c,key,prev);
        JS_FreeValue(c,prev);
        if(same) {
            JSValue old=JS_GetPropertyUint32(c,prior[1],i);
            if(JS_IsException(old))goto done;
            same=same_layout_input(c,a,old);
            JS_FreeValue(c,old);
            if(same<0)goto done;
            if(same) {
                if(same!=2 && !known && *numeric) {
                    for(int j=0;j<29;j++) {
                        JSValue x=JS_GetPropertyUint32(c,a,j);
                        if(JS_IsException(x))goto done;
                        if(!JS_IsNumber(x))*numeric=0;
                        JS_FreeValue(c,x);
                        if(!*numeric)break;
                    }
                }
                status=0;
                goto done;
            }
        }
    }
    double v[31]={i};
    if(JS_ToFloat64(c,v+1,key)<0)goto done;
    // The numeric fast path checks the exact array length as well.
    if(!JS_CopyNumberArray(c,a,29,v+2)) {
        int64_t len;
        if(JS_GetLength(c,a,&len)<0)goto done;
        if(len!=29){status=-2;goto done;}
        if(read_layout_numbers(c,a,0,29,v+2,numeric)<0)goto done;
    }
    status=decode_layout_row(v,row)?1:-2;
done:
    JS_FreeValue(c,a);
    JS_FreeValue(c,key);
    return status;
}

static JSValue dense_layout_boxes(JSContext *c,JSValueConst previous,
        const layout_box_t *out,int count,int changed,int nrows,int numeric) {
    JSValue *boxes=js_mallocz(c,count*sizeof(*boxes));
    if(!boxes)return JS_EXCEPTION;
    for(int j=0;j<changed;j++) {
        JSValue xywh[]={JS_NewInt32(c,out[j].x),JS_NewInt32(c,out[j].y),
                        JS_NewInt32(c,out[j].w),JS_NewInt32(c,out[j].h)};
        JSValue box=JS_NewArrayFrom(c,4,xywh);
        if(JS_IsException(box))goto error;
        boxes[out[j].slot]=box;
    }
    for(int i=0;i<count;i++)if(!JS_IsArray(boxes[i])) {
        boxes[i]=JS_GetPropertyUint32(c,previous,i);
        if(JS_IsException(boxes[i]))goto error;
        if(!JS_IsArray(boxes[i])) {
            JS_ThrowTypeError(c,"missing retained layout box");
            goto error;
        }
    }
    JSValue result=JS_NewArrayFrom(c,count,boxes);
    js_free(c,boxes);
    if(JS_IsException(result))return result;
    if(JS_DefinePropertyValueStr(c,result,"numeric",JS_NewBool(c,numeric),0)<0 ||
       JS_DefinePropertyValueStr(c,result,"submitted",JS_NewInt32(c,nrows),0)<0 ||
       JS_DefinePropertyValueStr(c,result,"changed",JS_NewInt32(c,changed),0)<0) {
        JS_FreeValue(c,result);
        return JS_EXCEPTION;
    }
    return result;
error:
    for(int i=0;i<count;i++)JS_FreeValue(c,boxes[i]);
    js_free(c,boxes);
    return JS_EXCEPTION;
}

static JSValue submit_layout(JSContext *c,int argc,JSValueConst *args,int dense) {
    // P4_INPUT
    if(argc!=6 || (!dense && !JS_IsBool(args[4])))return JS_FALSE;
    int32_t params[4];
    for(int i=0;i<(dense?3:4);i++) {
        double value;
        if(!JS_IsNumber(args[i]))return JS_FALSE;
        if(JS_ToFloat64(c,&value,args[i])<0)return JS_EXCEPTION;
        if(!(value>=0 && value<=INT32_MAX && (int32_t)value==value))return JS_FALSE;
        params[i]=(int32_t)value;
    }
    if(dense) {
        int64_t n,k;
        if(!JS_IsArray(args[3])||!JS_IsArray(args[4]))return JS_FALSE;
        if(JS_GetLength(c,args[4],&n)<0 || JS_GetLength(c,args[3],&k)<0)return JS_EXCEPTION;
        if(n<1 || n>4096 || n!=k)return JS_FALSE;
        params[3]=(int32_t)n;
    }
    int w=params[0], h=params[1], pass=params[2], count=params[3];
    int full=dense?JS_IsNull(args[5])||JS_IsUndefined(args[5]):JS_ToBool(c,args[4]);
    if(w<1 || h<1 || pass>1 || count<1 || count>4096)return JS_FALSE;
    int nrows;
    JSValue src=args[5], buffer=JS_UNDEFINED, result=JS_FALSE;
    const double *typed=NULL;
    layout_row_t *rows=NULL;
    layout_box_t *out=NULL;
    JSValue *values=NULL;
    int numeric=1, known=0;
    JSValue prior[3]={JS_UNDEFINED,JS_UNDEFINED,JS_UNDEFINED};
    if(dense) {
        if(!full) {
            const char *names[]={"keys","rows","boxes"};
            for(int j=0;j<3;j++) {
                prior[j]=JS_GetPropertyStr(c,src,names[j]);
                if(JS_IsException(prior[j])){result=JS_EXCEPTION;goto done;}
                if(!JS_IsArray(prior[j]))goto done;
            }
            JSValue flag=JS_GetPropertyStr(c,prior[2],"numeric");
            if(JS_IsException(flag)){result=JS_EXCEPTION;goto done;}
            known=JS_IsBool(flag)&&JS_ToBool(c,flag);
            JS_FreeValue(c,flag);
        }
        nrows=count;
    } else if(JS_IsArray(src)) {
        int64_t len;
        if(JS_GetLength(c,src,&len)<0)return JS_EXCEPTION;
        if(len<0 || len%3 || len>count*3)return JS_FALSE;
        nrows=len/3;
    } else {
        if(JS_GetTypedArrayType(src)!=JS_TYPED_ARRAY_FLOAT64)return JS_FALSE;
        size_t offset,length,size;
        buffer=JS_GetTypedArrayBuffer(c,src,&offset,&length,NULL);
        if(JS_IsException(buffer))return JS_EXCEPTION;
        size_t stride=31*sizeof(double);
        if(length%stride || length/stride>(size_t)count)goto done;
        nrows=length/stride;
        if(nrows) {
            uint8_t *base=JS_GetArrayBuffer(c,&size,buffer);
            if(!base){result=JS_EXCEPTION;goto done;}
            if(offset>size || length>size-offset)goto done;
            typed=(const double *)(base+offset);
        }
    }
    if(full && nrows!=count)goto done;
    if(nrows) {
        rows=js_malloc(c,nrows*sizeof(*rows));
        if(!rows){result=JS_EXCEPTION;goto done;}
    }
    if(dense) {
        nrows=0;
        for(int i=0;i<count;i++) {
            int ok=dense_layout_row(c,args[3],args[4],full?NULL:prior,i,rows+nrows,&numeric,known);
            if(ok<0){if(ok==-1)result=JS_EXCEPTION;goto done;}
            nrows+=ok;
        }
    } else for(int i=0;i<nrows;i++) {
        int ok=typed?decode_layout_row(typed+i*31,rows+i):read_layout_row(c,src,i,rows+i);
        if(ok<=0){if(ok<0)result=JS_EXCEPTION;goto done;}
    }
    out=js_malloc(c,count*sizeof(*out));
    if(!out){result=JS_EXCEPTION;goto done;}
    layout_stats_t stats={0};
    int changed=layout_patch(layout_surface,pass,w,h,count,full,rows,nrows,out,&stats);
    // P4_OUTPUT
    if(changed<0 || changed>count)goto done;
    if(dense) {
        result=dense_layout_boxes(c,prior[2],out,count,changed,nrows,numeric);
        /* A second text pass can reuse the first pass diff if both
         * snapshots still match. Large updates keep the dense path. */
        if(!pass && !full && nrows<=64 && !JS_IsException(result)) {
            JSValue ids[64];
            for(int i=0;i<nrows;i++)ids[i]=JS_NewInt32(c,rows[i].slot);
            JSValue slots=JS_NewArrayFrom(c,nrows,ids);
            if(JS_IsException(slots) || JS_DefinePropertyValueStr(c,result,"inputSlots",slots,0)<0) {
                JS_FreeValue(c,result);
                result=JS_EXCEPTION;
            }
        }
    } else {
        if(changed) {
            values=js_malloc(c,changed*5*sizeof(*values));
            if(!values){result=JS_EXCEPTION;goto done;}
        }
        for(int i=0;i<changed;i++) {
            values[5*i]=JS_NewInt32(c,out[i].slot);
            values[5*i+1]=JS_NewInt32(c,out[i].x);
            values[5*i+2]=JS_NewInt32(c,out[i].y);
            values[5*i+3]=JS_NewInt32(c,out[i].w);
            values[5*i+4]=JS_NewInt32(c,out[i].h);
        }
        result=JS_NewArrayFrom(c,changed*5,values);
    }
    // P4_DONE
done:
    for(int j=0;j<3;j++)JS_FreeValue(c,prior[j]);
    js_free(c,values);
    js_free(c,out);
    js_free(c,rows);
    JS_FreeValue(c,buffer);
    return result;
}

static JSValue native_layout_patch(JSContext *c, JSValueConst self, int argc, JSValueConst *args) {
    return submit_layout(c,argc,args,0);
}

static JSValue native_layout_dense(JSContext *c, JSValueConst self, int argc, JSValueConst *args) {
    return submit_layout(c,argc,args,1);
}

static JSValue native_layout(JSContext *c, JSValueConst self, int argc, JSValueConst *args) {
    int64_t count;
    if(argc!=3 || !JS_IsArray(args[2]) || JS_GetLength(c,args[2],&count)<0 || count>4096)
        return JS_ThrowRangeError(c,"invalid layout batch");
    layout_reset();
    for(int i=0;i<count;i++) {
        JSValue row=JS_GetPropertyUint32(c,args[2],i);
        int64_t n;
        if(JS_IsException(row)) return JS_EXCEPTION;
        if(!JS_IsArray(row) || JS_GetLength(c,row,&n)<0 || n!=29) {
            JS_FreeValue(c,row);
            return JS_ThrowTypeError(c,"invalid layout style");
        }
        JSValue a[29];
        int j=0;
        for(;j<29;j++) {
            a[j]=JS_GetPropertyUint32(c,row,j);
            if(JS_IsException(a[j])) break;
        }
        JS_FreeValue(c,row);
        JSValue id=j==29?native_call(c,self,29,a,0):JS_EXCEPTION;
        while(j>0) JS_FreeValue(c,a[--j]);
        if(JS_IsException(id)) return JS_EXCEPTION;
        JS_FreeValue(c,id);
    }
    if(JS_IsException(native_call(c,self,2,args,1))) return JS_EXCEPTION;
    JSValue boxes=JS_NewArray(c);
    if(JS_IsException(boxes)) return JS_EXCEPTION;
    for(int i=0;i<count;i++) {
        JSValue id=JS_NewInt32(c,i);
        JSValue box=native_call(c,self,1,&id,2);
        if(JS_IsException(box) || JS_SetPropertyUint32(c,boxes,i,box)<0) {
            JS_FreeValue(c,boxes);
            return JS_EXCEPTION;
        }
    }
    return boxes;
}

static int exception(void) {
    JSValue error = JS_GetException(ctx);
    const char *msg = JS_ToCString(ctx,error);
    printf("nsh: %s\n", msg ? msg : "QuickJS exception");
    if (msg) JS_FreeCString(ctx,msg);
    JSValue trace = JS_GetPropertyStr(ctx,error,"stack");
    msg = JS_ToCString(ctx,trace);
    if (msg) { printf("%s\n",msg); JS_FreeCString(ctx,msg); }
    JS_FreeValue(ctx,trace);
    JS_FreeValue(ctx,error);
    failed = 1;
    return -1;
}

static int drain_jobs(void) {
    JSContext *job;
    for (int n = 0; n < 1024; ++n) {
        int status = JS_ExecutePendingJob(rt,&job);
        if (status < 0) return exception();
        if (status == 0) return 0;
    }
    failed = 1;
    printf("nsh: too many pending jobs\n");
    return -1;
}

static int call(const char *name, int n, JSValue *args, int *out) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx,global,name);
    JSValue ret = JS_Call(ctx,fn,global,n,args);
    JS_FreeValue(ctx,fn);
    JS_FreeValue(ctx,global);
    if (JS_IsException(ret)) return exception();
    int bad = out && JS_ToInt32(ctx,out,ret);
    JS_FreeValue(ctx,ret);
    if (bad) return exception();
    // A test's pending press resumes only after libx committed the frame.
    return testing ? 0 : drain_jobs();
}

static char directory[FS_FULL_NAME_MAX];

#if defined(NSH_WAYLAND) && defined(EW_P5_TRACE)
int nsh_phase(int);
#else
static inline int nsh_phase(int stage) { return 0; }
#endif

static JSValue read_source_file(const char *path, int evaluate) {
    FILE *f = fopen(path,"rb");
    if (!f) return evaluate ? JS_ThrowInternalError(ctx,"cannot load %s",path) : JS_UNDEFINED;
    fseek(f,0,SEEK_END);
    long size = ftell(f);
    fseek(f,0,SEEK_SET);
    char *data = size > 0 && size <= 2097152 ? malloc(size + 1) : NULL;
    int ok = data && fread(data,1,size,f) == (size_t)size;
    fclose(f);
    if (!ok) {
        free(data);
        return JS_ThrowInternalError(ctx,"invalid source %s",path);
    }
    data[size] = 0;
    nsh_phase(3);
    JSValue src = !evaluate ? JS_NewStringLen(ctx,data,size)
                        : JS_Eval(ctx,data,size,path,JS_EVAL_TYPE_GLOBAL);
    free(data);
    return src;
}

static JSValue read_source(const char *path,int evaluate) {
    int previous=nsh_phase(1);
    JSValue src=read_source_file(path,evaluate);
    nsh_phase(previous);
    return src;
}

static int source_type(const char *name) {
    const char *ext = strrchr(name,'.');
    return ext && (!strcmp(ext,".tsx") || !strcmp(ext,".ts"));
}

/* Validate again here: application code can invoke the binding directly.
 * EwokOS VFS has no symbolic links. Only normalized descendants are allowed. */
static JSValue read_module(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) {
    if (argc != 1) return JS_ThrowTypeError(c,"expected a module path");
    size_t n;
    const char *name = JS_ToCStringLen(c,&n,argv[0]);
    if (!name) return JS_EXCEPTION;
    char path[FS_FULL_NAME_MAX];
    if(n==sizeof("@ewok/ui.tsx")-1 && !memcmp(name,"@ewok/ui.tsx",n)) {
        JS_FreeCString(c,name);
        return read_source("/apps/nsh/res/p11/ui.tsx",0);
    }
    size_t prefix = strlen(directory);
    int valid = n && n < sizeof(path) - prefix && n == strlen(name)
             && (source_type(name) || (n>5 && !strcmp(name+n-5,".json"))) && !strchr(name,'\\');
    for (const char *part = name; valid;) {
        size_t len = strcspn(part,"/");
        if (!len || len >= FS_NODE_NAME_MAX ||
            (len == 1 && *part == '.') || (len == 2 && !memcmp(part,"..",2)))
            valid = 0;
        if (!part[len]) break;
        part += len + 1;
    }
    if (valid) {
        memcpy(path,directory,prefix);
        memcpy(path+prefix,name,n+1);
    }
    JS_FreeCString(c,name);
    if (!valid) return JS_ThrowTypeError(c,"invalid module path");
    JSValue src = read_source(path,0);
    if (!JS_IsUndefined(src) && !JS_IsException(src)) printf("nsh: loaded %s\n",path);
    return src;
}

static int load(const char *path, const char *entry) {
    JSValue src = read_source(path,!entry);
    if (JS_IsUndefined(src) && entry) {
        printf("nsh: cannot open %s\n",path);
        return -1;
    }
    if (JS_IsException(src)) return exception();
    JSValue args[] = {src,JS_NewString(ctx,path + (entry ? strlen(directory) : 0))};
    int status = entry ? call(entry,2,args,NULL) : 0;
    JS_FreeValue(ctx,args[1]);
    JS_FreeValue(ctx,src);
    if (!status) printf("nsh: loaded %s\n",path);
    return status;
}

#ifdef NSH_WAYLAND
#include "wayland.h"
void nsh_cache_init(JSContext *,JSValueConst,const char *);
JSValue nsh_runtime(JSContext *);
void nsh_cache_report(int status);

void nsh_wl_blur(void) {
    if(!failed) call("nshBlur",0,NULL,NULL);
}

int nsh_wl_editor(void) {
    int editor=0;
    budget=100000;
    if(failed || call("nshEditor",0,NULL,&editor)) return 0;
    return editor;
}

int nsh_wl_edit(const char *text,int command) {
    if(failed) return 0;
    budget=100000;
    JSValue a[]={JS_NewString(ctx,text),JS_NewInt32(ctx,command)};
    int error=call("nshCommit",2,a,NULL);
    JS_FreeValue(ctx,a[0]);
    return !error && signal_dirty();
}

int nsh_wl_copy(char *out,unsigned size) {
    if(failed) return 0;
    budget=100000;
    JSValue global=JS_GetGlobalObject(ctx);
    JSValue fn=JS_GetPropertyStr(ctx,global,"nshCopyText");
    JSValue value=JS_Call(ctx,fn,global,0,NULL);
    JS_FreeValue(ctx,fn);
    JS_FreeValue(ctx,global);
    if(JS_IsException(value)) { exception(); return 0; }
    size_t n=0;
    const char *s=JS_IsString(value) ? JS_ToCStringLen(ctx,&n,value):NULL;
    int valid=s && n<size && !memchr(s,0,n);
    if(valid) memcpy(out,s,n+1);
    if(s) JS_FreeCString(ctx,s);
    JS_FreeValue(ctx,value);
    return valid;
}

int nsh_wl_gesture(int kind,int x,int y,int dx,int dy) {
    if(failed) return 0;
    budget=100000;
    JSValue a[]={JS_NewInt32(ctx,kind),JS_NewInt32(ctx,x),JS_NewInt32(ctx,y),
                 JS_NewInt32(ctx,dx),JS_NewInt32(ctx,dy)};
    return !call("nshGesture",5,a,NULL) && signal_dirty();
}

static JSValue feature(JSContext *c,JSValueConst self,int argc,JSValueConst *argv) {
    static const char *names[]={"compiler","plot","terminal","shader","media","webview"};
    if(argc!=1) return JS_ThrowTypeError(c,"Expected feature");
    const char *name=JS_ToCString(c,argv[0]);
    if(!name) return JS_EXCEPTION;
    JSValue result=JS_UNDEFINED;
    for(size_t i=0;i<sizeof(names)/sizeof(*names);i++) if(!strcmp(name,names[i])) {
        char path[64];
        snprintf(path,sizeof(path),"/apps/nsh/res/%s.js",name);
        result=read_source(path,1);
        break;
    }
    JS_FreeCString(c,name);
    return result;
}

static int load_runtime(void) {
    JSValue value=nsh_runtime(ctx);
    if(JS_IsException(value)) return exception();
    JS_FreeValue(ctx,value);
    return 0;
}
#endif

#ifdef NSH_WAYLAND
#include "p11.h"
#include "../ewwayd/theme-ink.h"
#include "dpi.h"
#include "../ewwayd/prefs.h"
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#define INSTALL(name) extern void name(JSContext*,JSValueConst,const char*) __attribute__((weak))
INSTALL(p11_daily_install);
INSTALL(p11_online_install);
INSTALL(p11_desktop_install);
static int dark,theme_received;
void p16_theme(const ew_theme_t *t,int reduced) {
    if(failed) return;
    dark=t->dark;
    theme_received=1;
    budget=100000;
    JSValue value=JS_NewObject(ctx);
#define TOKEN(name) JS_SetPropertyStr(ctx,value,#name,JS_NewUint32(ctx,t->name))
    JS_SetPropertyStr(ctx,value,"reduced",JS_NewBool(ctx,reduced));
    TOKEN(id); TOKEN(dark); TOKEN(preview); TOKEN(gap); TOKEN(font); TOKEN(radius);
    TOKEN(shadow); TOKEN(icons); TOKEN(wallpaper); TOKEN(bg); TOKEN(surface); TOKEN(ink);
    TOKEN(muted); TOKEN(accent); TOKEN(on_accent); TOKEN(focus); TOKEN(border);
    TOKEN(terminal_fg); TOKEN(terminal_bg); TOKEN(cursor); TOKEN(selection);
    TOKEN(editor_bg); TOKEN(editor_fg);
    JS_SetPropertyStr(ctx,value,"selection_ink",JS_NewUint32(ctx,ew_selection_ink(t)));
#undef TOKEN
    int ok=!call("p16ThemeChanged",1,&value,NULL);
    JS_FreeValue(ctx,value);
    if(ok && p11) klog("P16_APP key=%s id=%u preview=%u bg=%x reduced=%d\n",p11->key,t->id,t->preview,t->bg,reduced);
}
static int dark_pref(void) {
    int bits=prefs_load();
    return bits>=0 ? (bits>>16)&1:dark;
}
void p11_theme(int value) {
    if(!p11 || failed || theme_received) return;
    if(value<0) value=dark_pref();
    if(value==dark) return;
    dark=value;
    budget=100000;
    JSValue arg=JS_NewBool(ctx,dark);
    call("p11ThemeChanged",1,&arg,NULL);
}
static void install_language(JSValue global) {
    const char *lang=getenv("NSH_LANG");
    if(!lang) lang=getenv("LANG");
    JS_SetPropertyStr(ctx,global,"p11Chinese",JS_NewBool(ctx,lang && !strncmp(lang,"zh",2)));
}
static void p11_install(JSValue global) {
    if(!p11) return;
    dark=dark_pref();
    const char *page=getenv("EW_SETTINGS_PAGE");
    JS_SetPropertyStr(ctx,global,"p15Fonts",JS_NewBool(ctx,page && !strcmp(page,"fonts")));
    JS_SetPropertyStr(ctx,global,"p11Dark",JS_NewBool(ctx,dark));
    if(p11_daily_install) p11_daily_install(ctx,global,p11->key);
    if(p11_online_install) p11_online_install(ctx,global,p11->key);
    if(p11_desktop_install) p11_desktop_install(ctx,global,p11->key);
}
void p11_metrics(const char *event) {
    if(!p11) return;
    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(rt,&usage);
    klog("P11_JS key=%s event=%s bytes=%u objects=%u\n",p11->key,event,
        (unsigned)usage.malloc_size,(unsigned)usage.obj_count);
}
#endif
int nsh_open(const char *path) {
    static const char *names[] = {"nativeAdd","nativeCompute","nativeBox","nativeRect",
                                  "nativeText","nativeMeasure","nativeSignal","nativeTouch","nativeClip","nativeIcon","nativeLog"};
    if (strlen(path) >= sizeof(directory) || !source_type(path)) {
        printf("nsh: expected a .ts or .tsx entry\n");
        return -1;
    }
    const char *slash = strrchr(path,'/');
    if (slash) memcpy(directory,path,slash + 1 - path);
    if (!strcmp(path,"/apps/nsh/res/gallery/App.tsx"))
        strcpy(directory,"/apps/nsh/res/");
    rt = JS_NewRuntime();
    if (!rt) return -1;
    JS_SetMemoryLimit(rt,64*1024*1024);
    JS_SetMaxStackSize(rt,gallery ? NSH_GALLERY_STACK/2 : NSH_APP_STACK/2);
    budget = 150000;
    JS_SetInterruptHandler(rt,interrupt,NULL);
    ctx = JS_NewContext(rt);
    if (!ctx) return -1;
    JSValue global = JS_GetGlobalObject(ctx);
    if (!strcmp(path,NSH_SETTINGS_ENTRY)) register_settings(ctx,global);
    if (!strcmp(path,NSH_ACTIVITY_ENTRY)) register_activity(ctx,global);
    if (!strcmp(path,NSH_XPROCS_ENTRY)) register_process(ctx,global);
    register_widgets(ctx,global);
    JS_SetPropertyStr(ctx,global,"nativeLayoutMatchNodes",JS_NewCFunction(ctx,native_layout_match_nodes,"nativeLayoutMatchNodes",3));
    JS_SetPropertyStr(ctx,global,"nativeLayoutSameRows",JS_NewCFunction(ctx,native_layout_same_rows,"nativeLayoutSameRows",2));
    JS_SetPropertyStr(ctx,global,"nativeLayoutDense",JS_NewCFunction(ctx,native_layout_dense,"nativeLayoutDense",6));
    JS_SetPropertyStr(ctx,global,"nativeLayoutPatch",JS_NewCFunction(ctx,native_layout_patch,"nativeLayoutPatch",6));
    JS_SetPropertyStr(ctx,global,"nativeLayout",JS_NewCFunction(ctx,native_layout,"nativeLayout",3));
    register_desktop(ctx,global);
    register_sound(ctx,global);
    register_web(ctx,global);
    register_standard(ctx,global,path);
    JS_SetPropertyStr(ctx,global,"nativeModule",JS_NewCFunction(ctx,read_module,"nativeModule",1));
    extern void install_shader(JSContext *, JSValueConst);
    install_shader(ctx,global);
    JS_SetPropertyStr(ctx,global,"nativeVideo",JS_NewCFunction(ctx,draw_video,"nativeVideo",6));
    JS_SetPropertyStr(ctx,global,"videoInfo",JS_NewCFunction(ctx,video_info,"videoInfo",1));
    if (demo) JS_SetPropertyStr(ctx,global,"galleryDemo",JS_NewString(ctx,demo));
    const char *section=getenv("NSH_GALLERY_SECTION");
    if (section) JS_SetPropertyStr(ctx,global,"gallerySection",JS_NewString(ctx,section));
    for (int i = 0; i < (nsh_gallery_test()?11:10); ++i)
        JS_SetPropertyStr(ctx,global,names[i],JS_NewCFunctionMagic(ctx,native_call,names[i],0,JS_CFUNC_generic_magic,i));
#ifdef NSH_WAYLAND
    if(dpi_active()) {
        JS_SetPropertyStr(ctx,global,"p12Active",JS_TRUE);
        JS_SetPropertyStr(ctx,global,"p12Scale",JS_NewInt32(ctx,dpi_scale()));
        JS_SetPropertyStr(ctx,global,"p12Font",JS_NewInt32(ctx,dpi_font()));
        JS_SetPropertyStr(ctx,global,"p12Touch",JS_NewBool(ctx,dpi_touch()));
    }
    if(p11 || !strcmp(path,NSH_ACTIVITY_ENTRY)) install_language(global);
    p11_install(global);
    nsh_cache_init(ctx,global,directory);
    JS_SetPropertyStr(ctx,global,"nativeFeature",JS_NewCFunction(ctx,feature,"nativeFeature",1));
    JS_FreeValue(ctx,global);
    if(load("/apps/nsh/res/api.js",NULL) || load("/apps/nsh/res/standard-web.js",NULL)
       || load("/apps/nsh/res/standard.js",NULL) || load("/apps/nsh/res/base.js",NULL)
       || load_runtime()) return -1;
    nsh_stage("runtime");
    nsh_phase(3);
    int status=load(path,"loadApp");
    nsh_phase(0);
    nsh_cache_report(status);
    if(!status) nsh_stage("entry");
    return status;
#else
    JS_FreeValue(ctx,global);
    return load("/apps/nsh/res/compiler.js",NULL) || load("/apps/nsh/res/api.js",NULL)
        || load("/apps/nsh/res/standard-web.js",NULL)
        || load("/apps/nsh/res/standard.js",NULL)
        || load("/apps/nsh/res/terminal.js",NULL)
        || load("/apps/nsh/res/plot.js",NULL) || load("/apps/nsh/res/base.js",NULL) || load("/apps/nsh/res/runtime.js",NULL)
        || load("/apps/nsh/res/shader.js",NULL)
        || load("/apps/nsh/res/media.js",NULL)
        || load("/apps/nsh/res/desktop.js",NULL)
        || load("/apps/nsh/res/webview.js",NULL)
        || load(path,"loadApp");
#endif
}

int nsh_failed(void) { return failed; }

void nsh_close(void) {
    widgets_window(-1,1);
    nsh_sound_close();
    close_web();
    nsh_video_close();
    if (ctx) JS_FreeContext(ctx);
    if (rt) JS_FreeRuntime(rt);
    layout_clear();
    layout_surface=0;
    signal_reset();
}

void nsh_desktop_event(int id,int event){
    if (layout_surface != id || event == 1) layout_legacy_clear();
    if (event == 1) layout_release(id);
    layout_surface = id;
    widgets_window(id,event);
    budget=100000;
    JSValue args[]={JS_NewInt32(ctx,id),JS_NewInt32(ctx,event)};
    /* Activation (event zero) is part of the surrounding render, timer
     * or input call. Other desktop callbacks own their dirty latch. A
     * closed window has already released its slot, so legacy writes fall
     * back to the surviving root. Explicit surface marks always win. */
    if(event)desktop_dispatch_begin();
    if(!failed)call("desktopEvent",2,args,NULL);
    if(event)desktop_dispatch_end(event==1 ? 0 : id,signal_dirty()!=0);
}
void nsh_render(int w,int h) {
    budget = 100000;
    if (failed) return;
    JSValue args[] = {JS_NewInt32(ctx,w),JS_NewInt32(ctx,h)};
    layout_reset();
    call("render",2,args,NULL);
    pending=signal_dirty() && passes++ < 3;
    if (!pending) passes=0;
}

int nsh_tick(void) {
    nsh_sound_pump();
    budget=100000;
    if (failed || call("runTimers",0,NULL,NULL)) return 0;
    return signal_dirty();
}

int nsh_scroll(int x,int y,int delta) {
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y),JS_NewInt32(ctx,delta)};
    int changed=0;
    budget=100000;
    if(failed || call("scrollAt",3,args,&changed))return 0;
    /* A handled wheel can move a native viewport without a JS signal.
     * Conversely a callback may mutate a signal but decline the wheel.
     * Always drain the latch, including the handled case. */
    int dirty=signal_dirty();
    return changed || dirty;
}

int nsh_drag(int x,int y,int phase) {
    if (failed) return 0;
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y),JS_NewInt32(ctx,phase)};
    budget = 100000;
    if (call("dragAt",3,args,NULL)) return 0;
    return signal_dirty();
}

int nsh_hover(int x,int y) {
    if (failed) return 0;
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y)};
    budget = 100000;
    if (call("hoverAt",2,args,NULL)) return 0;
    return signal_dirty();
}

int nsh_press(int x,int y) {
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y)};
    budget = 100000;
    if (failed || call("press",2,args,NULL)) return 0;
    return signal_dirty();
}

int nsh_key(int key,int down,int shift,int ctrl) {
    JSValue args[] = {JS_NewInt32(ctx,key),JS_NewInt32(ctx,down),
                      JS_NewInt32(ctx,shift),JS_NewInt32(ctx,ctrl)};
    budget = 100000;
    int close = 0;
    if (failed || call("keyEvent",4,args,&close)) return -1;
    int dirty=signal_dirty();
    if(close){
        desktop_dispatch_end(0,dirty!=0);
        return -1;
    }
    return dirty;
}

int nsh_test_step(int start) {
    testing = 1;
    budget = 5000;
    if (failed || (start && load("/apps/nsh/res/App.test.tsx","runTest"))) return -2;
    if (drain_jobs()) return -2;
    int out;
    return call("testStep",0,NULL,&out) ? -2 : out;
}
