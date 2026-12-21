/* Cool CAS Hybrid Recovery installer. MIT license. miniz is licensed separately. */
#define _FILE_OFFSET_BITS 64
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/sysmacros.h>
#include <linux/fs.h>
#include <linux/dm-ioctl.h>
#include "miniz.h"

typedef struct { uint32_t h[8]; uint64_t bytes; unsigned char block[64]; size_t used; } Sha;
static uint32_t rr(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void sha_block(Sha*s,const unsigned char*p){
 static const uint32_t k[64]={0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
 uint32_t w[64],a,b,c,d,e,f,g,h;
 for(int i=0;i<16;i++)w[i]=((uint32_t)p[4*i]<<24)|((uint32_t)p[4*i+1]<<16)|((uint32_t)p[4*i+2]<<8)|p[4*i+3];
 for(int i=16;i<64;i++){uint32_t x=w[i-15],y=w[i-2];w[i]=w[i-16]+(rr(x,7)^rr(x,18)^(x>>3))+w[i-7]+(rr(y,17)^rr(y,19)^(y>>10));}
 a=s->h[0];b=s->h[1];c=s->h[2];d=s->h[3];e=s->h[4];f=s->h[5];g=s->h[6];h=s->h[7];
 for(int i=0;i<64;i++){uint32_t t1=h+(rr(e,6)^rr(e,11)^rr(e,25))+((e&f)^(~e&g))+k[i]+w[i];uint32_t t2=(rr(a,2)^rr(a,13)^rr(a,22))+((a&b)^(a&c)^(b&c));h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;}
 s->h[0]+=a;s->h[1]+=b;s->h[2]+=c;s->h[3]+=d;s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;
}
static void sha_init(Sha*s){static const uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};memset(s,0,sizeof(*s));memcpy(s->h,h,sizeof(h));}
static void sha_add(Sha*s,const void*data,size_t n){const unsigned char*p=data;s->bytes+=n;while(n){size_t k=64-s->used;if(k>n)k=n;memcpy(s->block+s->used,p,k);s->used+=k;p+=k;n-=k;if(s->used==64){sha_block(s,s->block);s->used=0;}}}
static void sha_end(Sha*s,unsigned char out[32]){uint64_t bits=s->bytes*8;unsigned char pad[128]={0x80};size_t n=s->used<56?56-s->used:120-s->used;sha_add(s,pad,n);for(int i=0;i<8;i++)pad[i]=(unsigned char)(bits>>(56-8*i));sha_add(s,pad,8);for(int i=0;i<8;i++)for(int j=0;j<4;j++)out[4*i+j]=(unsigned char)(s->h[i]>>(24-8*j));}
static void hex32(const unsigned char*d,char out[65]){static const char h[]="0123456789abcdef";for(int i=0;i<32;i++){out[2*i]=h[d[i]>>4];out[2*i+1]=h[d[i]&15];}out[64]=0;}
static int sha_selftest(void){Sha s;unsigned char d[32];char h[65];sha_init(&s);sha_add(&s,"abc",3);sha_end(&s,d);hex32(d,h);return !strcmp(h,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");}

typedef struct { const char*name;uint64_t input_size,output_size;const char*sha;int sparse; } Spec;
#include "image_specs.h"
#define COUNT ((unsigned)(sizeof(specs)/sizeof(specs[0])))
static int ui=-1;
static void message(const char*fmt,...){char b[1000];va_list a;va_start(a,fmt);vsnprintf(b,sizeof(b),fmt,a);va_end(a);if(ui>=0)dprintf(ui,"ui_print %s\nui_print\n",b);else fprintf(stderr,"%s\n",b);}
static void progress(double p){if(p<0)p=0;if(p>1)p=1;if(ui>=0)dprintf(ui,"set_progress %.6f\n",p);}
static int die(const char*what){message("ERROR: %s",what);return 1;}
static uint16_t u16(const unsigned char*p){return (uint16_t)p[0]|((uint16_t)p[1]<<8);}
static uint32_t u32(const unsigned char*p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
enum { FILE_HEADER,FILE_EXTRA,CHUNK_HEADER,CHUNK_EXTRA,RAW,FILL,CRC,DONE };
typedef struct {
 const Spec*spec;int fd,state,next;int failed;char error[180];
 uint64_t input,output,left,chunk_bytes,skip;uint32_t chunks,seen,block_size,chunk_header_size,header_crc,crc;uint16_t kind;
 unsigned char buf[32];size_t have,need;Sha input_hash,output_hash;int hash_output;double base,span;unsigned last_percent;
} Stream;
static int stream_error(Stream*s,const char*e){s->failed=1;snprintf(s->error,sizeof(s->error),"%s: %s",s->spec->name,e);return 0;}
static int emit(Stream*s,const unsigned char*p,size_t n){
 if(s->output>s->spec->output_size||n>s->spec->output_size-s->output)return stream_error(s,"decoded data exceeds partition image size");
 if(s->hash_output)sha_add(&s->output_hash,p,n);
 s->crc=(uint32_t)mz_crc32(s->crc,p,n);
 if(s->fd>=0){size_t at=0;while(at<n){ssize_t k=write(s->fd,p+at,n-at);if(k<0&&errno==EINTR)continue;if(k<=0)return stream_error(s,"block write failed");at+=(size_t)k;}}
 s->output+=n;return 1;
}
static int repeat(Stream*s,const unsigned char word[4],uint64_t n){unsigned char data[65536];for(size_t i=0;i<sizeof(data);i+=4)memcpy(data+i,word,4);while(n){size_t k=n>sizeof(data)?sizeof(data):(size_t)n;if(!emit(s,data,k))return 0;n-=k;}return 1;}
static void finish_chunk(Stream*s){s->seen++;s->have=0;s->need=12;s->state=s->seen==s->chunks?DONE:CHUNK_HEADER;}
static int start_chunk(Stream*s){
 if(s->kind==0xcac1){s->state=RAW;s->left=s->chunk_bytes;if(!s->left)finish_chunk(s);return 1;}
 if(s->kind==0xcac2){s->state=FILL;s->have=0;s->need=4;return 1;}
 if(s->kind==0xcac3){const unsigned char zero[4]={0};if(!repeat(s,zero,s->chunk_bytes))return 0;finish_chunk(s);return 1;}
 if(s->kind==0xcac4){s->state=CRC;s->have=0;s->need=4;return 1;}
 return stream_error(s,"unsupported sparse chunk type");
}
static int sparse_feed(Stream*s,const unsigned char*p,size_t n){
 while(n){
  if(s->state==DONE)return stream_error(s,"trailing data after sparse image");
  if(s->state==RAW){size_t k=s->left<n?(size_t)s->left:n;if(!emit(s,p,k))return 0;s->left-=k;p+=k;n-=k;if(!s->left)finish_chunk(s);continue;}
  if(s->state==FILE_EXTRA||s->state==CHUNK_EXTRA){size_t k=s->skip<n?(size_t)s->skip:n;s->skip-=k;p+=k;n-=k;if(!s->skip){if(s->state==FILE_EXTRA){s->state=CHUNK_HEADER;s->have=0;s->need=12;}else if(!start_chunk(s))return 0;}continue;}
  size_t k=s->need-s->have;if(k>n)k=n;memcpy(s->buf+s->have,p,k);s->have+=k;p+=k;n-=k;if(s->have!=s->need)continue;
  if(s->state==FILE_HEADER){
   uint16_t fh=u16(s->buf+8),ch=u16(s->buf+10);s->block_size=u32(s->buf+12);s->chunks=u32(s->buf+20);s->header_crc=u32(s->buf+24);
   if(u32(s->buf)!=0xed26ff3a||u16(s->buf+4)!=1||u16(s->buf+6)!=0||fh<28||fh>4096||ch<12||ch>4096||s->block_size!=4096||!s->chunks||s->chunks>1000000||(uint64_t)u32(s->buf+16)*s->block_size!=s->spec->output_size)return stream_error(s,"invalid sparse header/layout");
   s->chunk_header_size=ch;s->have=0;s->need=12;s->skip=fh-28;s->state=s->skip?FILE_EXTRA:CHUNK_HEADER;continue;
  }
  if(s->state==CHUNK_HEADER){
   s->kind=u16(s->buf);s->chunk_bytes=(uint64_t)u32(s->buf+4)*s->block_size;uint32_t total=u32(s->buf+8);uint64_t payload;
   if(s->kind==0xcac1)payload=s->chunk_bytes;else if(s->kind==0xcac2||s->kind==0xcac4)payload=4;else if(s->kind==0xcac3)payload=0;else return stream_error(s,"unknown sparse chunk");
   if(total<s->chunk_header_size||(uint64_t)total-s->chunk_header_size!=payload||s->seen>=s->chunks||s->chunk_bytes>s->spec->output_size-s->output||(s->kind==0xcac4&&s->chunk_bytes))return stream_error(s,"invalid sparse chunk length");
   s->skip=s->chunk_header_size-12;s->have=0;if(s->skip)s->state=CHUNK_EXTRA;else if(!start_chunk(s))return 0;continue;
  }
  if(s->state==FILL){if(!repeat(s,s->buf,s->chunk_bytes))return 0;finish_chunk(s);continue;}
  if(s->state==CRC){if(u32(s->buf)!=s->crc)return stream_error(s,"sparse CRC mismatch");finish_chunk(s);continue;}
  return stream_error(s,"invalid decoder state");
 }
 return 1;
}
static void stream_init(Stream*s,const Spec*sp,int fd,int hash_output,double base,double span){memset(s,0,sizeof(*s));s->spec=sp;s->fd=fd;s->state=FILE_HEADER;s->need=28;s->hash_output=hash_output;s->base=base;s->span=span;sha_init(&s->input_hash);sha_init(&s->output_hash);}
static size_t zip_callback(void*opaque,mz_uint64 offset,const void*data,size_t n){
 Stream*s=opaque;if(offset!=s->input||s->input>s->spec->input_size||n>s->spec->input_size-s->input){stream_error(s,"unexpected ZIP data offset/size");return 0;}
 if(s->hash_output)sha_add(&s->input_hash,data,n);
 s->input+=n;
 if(!(s->spec->sparse?sparse_feed(s,data,n):emit(s,data,n)))return 0;
 unsigned percent=(unsigned)(s->input*100/s->spec->input_size);if(percent!=s->last_percent){s->last_percent=percent;progress(s->base+s->span*(double)s->input/(double)s->spec->input_size);}
 return n;
}
static int process_image(mz_zip_archive*z,unsigned index,const Spec*sp,int fd,int hash_output,unsigned char out_sha[32],double base,double span){
 Stream s;stream_init(&s,sp,fd,hash_output,base,span);
 if(fd>=0&&lseek(fd,0,SEEK_SET)<0)return die("Cannot seek target block device");
 if(!mz_zip_reader_extract_to_callback(z,index,zip_callback,&s,0)){message("ERROR: %s",s.failed?s.error:mz_zip_get_error_string(mz_zip_get_last_error(z)));return 1;}
 if(s.input!=sp->input_size||s.output!=sp->output_size||(sp->sparse&&(s.state!=DONE||s.seen!=s.chunks||(s.header_crc&&s.header_crc!=s.crc))))return die("Truncated or inconsistent image data");
 if(hash_output){
  unsigned char digest[32];char hex[65];
  sha_end(&s.input_hash,digest);hex32(digest,hex);
  if(strcmp(hex,sp->sha))return die("Image SHA-256 mismatch");
  sha_end(&s.output_hash,out_sha);
 }
 if(fd>=0&&fsync(fd)<0)return die("Cannot flush partition writes");
 progress(base+span);return 0;
}

static int check_image_header(mz_zip_archive*zip,unsigned index,const Spec*sp){
 unsigned char head[28];
 size_t need=sp->sparse?sizeof(head):!strcmp(sp->name,"boot")?8:4;
 mz_zip_reader_extract_iter_state*it=mz_zip_reader_extract_iter_new(zip,index,0);
 if(!it){message("ERROR: Cannot open %s.img for header check",sp->name);return 1;}
 size_t got=mz_zip_reader_extract_iter_read(it,head,need);
 /* A prefix check intentionally stops decompression before EOF. The full
    streaming writer checks the ZIP CRC when it reaches EOF. */
 (void)mz_zip_reader_extract_iter_free(it);
 int valid=0;
 if(got==need){
  if(sp->sparse){
   valid=u32(head)==0xed26ff3a&&u16(head+4)==1&&u16(head+6)==0&&
         u16(head+8)>=28&&u16(head+8)<=4096&&
         u16(head+10)>=12&&u16(head+10)<=4096&&u32(head+12)==4096&&
         (uint64_t)u32(head+16)*4096==sp->output_size&&
         u32(head+20)>0&&u32(head+20)<=1000000;
  }else if(!strcmp(sp->name,"boot")){
   valid=!memcmp(head,"ANDROID!",8);
  }else if(!strcmp(sp->name,"dtbo")){
   static const unsigned char dtbo[]={0xd7,0xb7,0xab,0x1e};
   valid=!memcmp(head,dtbo,sizeof(dtbo));
  }else{
   valid=!memcmp(head,"AVB0",4);
  }
 }
 if(!valid){message("ERROR: Invalid image header: %s.img; no partitions written",sp->name);return 1;}
 return 0;
}

static int dependent(dev_t dev,dev_t target,int depth){
 if(dev==target)return 1;if(depth>16)return 1;
 char path[160];snprintf(path,sizeof(path),"/sys/dev/block/%u:%u/slaves",major(dev),minor(dev));DIR*d=opendir(path);if(!d)return 0;
 struct dirent*e;int found=0;
 while((e=readdir(d))){if(e->d_name[0]=='.')continue;char p[512];snprintf(p,sizeof(p),"%s/%s/dev",path,e->d_name);FILE*f=fopen(p,"r");unsigned a,b;if(f){if(fscanf(f,"%u:%u",&a,&b)==2&&dependent(makedev(a,b),target,depth+1))found=1;fclose(f);}if(found)break;}
 closedir(d);return found;
}
static int unescape_mount(char*out,size_t cap,const char*in){size_t n=0;while(*in){unsigned c=(unsigned char)*in++;if(c=='\\'){if(!in[0]||!in[1]||!in[2]||in[0]<'0'||in[0]>'7'||in[1]<'0'||in[1]>'7'||in[2]<'0'||in[2]>'7')return 0;c=(in[0]-'0')*64+(in[1]-'0')*8+in[2]-'0';in+=3;}if(!c||n+1>=cap)return 0;out[n++]=(char)c;}out[n]=0;return out[0]=='/';}
static int unmount_super_filesystems(dev_t target){
 char mounts[128][4096];unsigned count=0;FILE*f=fopen("/proc/self/mountinfo","r");if(!f)return die("Cannot inspect mounted filesystems");char*line=NULL;size_t len=0;
 while(getline(&line,&len,f)>0){unsigned a,b;char path[4096];if(sscanf(line,"%*u %*u %u:%u %*s %4095s",&a,&b,path)==3&&dependent(makedev(a,b),target,0)){if(count>=128||!unescape_mount(mounts[count],4096,path)){free(line);fclose(f);return die("Unsupported system mount layout");}count++;}}
 free(line);fclose(f);
 for(unsigned i=0;i<count;i++)for(unsigned j=i+1;j<count;j++)if(strlen(mounts[j])>strlen(mounts[i])){char t[4096];memcpy(t,mounts[i],4096);memcpy(mounts[i],mounts[j],4096);memcpy(mounts[j],t,4096);}
 for(unsigned i=0;i<count;i++){if(umount(mounts[i])<0)return die("System partition is busy; unmount it in Recovery and retry");}return 0;
}
static int allowed_dm(const char*n){
 const char*base[]={"system","system_ext","vendor","odm","product","mi_ext"};
 for(unsigned i=0;i<6;i++){size_t k=strlen(base[i]);if(!strncmp(n,base[i],k)&&(!n[k]||!strcmp(n+k,"_a")||!strcmp(n+k,"_b")||!strcmp(n+k,"-verity")))return 1;}return 0;
}
static int remove_holders(dev_t dev,int depth){
 if(depth>16)return die("Device mapper dependency loop");char dir[160];snprintf(dir,sizeof(dir),"/sys/dev/block/%u:%u/holders",major(dev),minor(dev));DIR*d=opendir(dir);if(!d)return die("Cannot inspect super device holders");struct dirent*e;char nodes[64][128];unsigned count=0;
 while((e=readdir(d))){if(e->d_name[0]=='.')continue;if(count>=64||strlen(e->d_name)>=sizeof(nodes[0])){closedir(d);return die("Too many mapped system devices");}strcpy(nodes[count++],e->d_name);}closedir(d);
 for(unsigned i=0;i<count;i++){
  char p[512],name[DM_NAME_LEN];unsigned a,b;snprintf(p,sizeof(p),"/sys/class/block/%s/dev",nodes[i]);FILE*f=fopen(p,"r");if(!f)return die("Cannot read mapped device identity");int ok=fscanf(f,"%u:%u",&a,&b)==2;fclose(f);if(!ok)return die("Bad mapped device identity");
  snprintf(p,sizeof(p),"/sys/class/block/%s/dm/name",nodes[i]);f=fopen(p,"r");if(!f)return die("Unexpected non-mapper super holder");ok=fgets(name,sizeof(name),f)!=NULL;fclose(f);if(!ok)return die("Cannot read mapper name");name[strcspn(name,"\r\n")]=0;
  if(!allowed_dm(name))return die("Unsupported active snapshot/mapping; cancel OTA snapshots and retry in Recovery");
  if(remove_holders(makedev(a,b),depth+1))return 1;
  int control=open("/dev/device-mapper",O_RDWR|O_CLOEXEC);if(control<0)control=open("/dev/mapper/control",O_RDWR|O_CLOEXEC);if(control<0)return die("Device-mapper control unavailable");
  /* Negotiate with the Recovery kernel, rather than assuming the build-host ABI minor. */
  struct dm_ioctl version;memset(&version,0,sizeof(version));version.version[0]=DM_VERSION_MAJOR;version.data_size=sizeof(version);
  if(ioctl(control,DM_VERSION,&version)<0){close(control);return die("Cannot negotiate device-mapper API");}
  struct dm_ioctl info;memset(&info,0,sizeof(info));memcpy(info.version,version.version,sizeof(info.version));info.data_size=sizeof(info);info.data_start=sizeof(info);snprintf(info.name,sizeof(info.name),"%s",name);
  int rc=ioctl(control,DM_DEV_REMOVE,&info);close(control);if(rc<0)return die("Mapped system device is still busy; reboot Recovery and retry");
 }
 d=opendir(dir);if(!d)return die("Cannot recheck device holders");int left=0;while((e=readdir(d)))if(e->d_name[0]!='.')left=1;closedir(d);return left?die("System mappings changed; no partition written"):0;
}
static int open_blocks(int fds[],dev_t devices[]){
 /* Identity-only denylist: never open userdata/metadata for writing or formatting. */
 const char*protected_names[]={"userdata","metadata"};dev_t protected_devices[2];
 for(unsigned i=0;i<2;i++){char p[160];struct stat st;snprintf(p,sizeof(p),"/dev/block/bootdevice/by-name/%s",protected_names[i]);if(stat(p,&st)<0||!S_ISBLK(st.st_mode))return die("Cannot identify protected Data partitions; no writes allowed");protected_devices[i]=st.st_rdev;}
 for(unsigned i=0;i<COUNT;i++){
  char path[160];snprintf(path,sizeof(path),"/dev/block/bootdevice/by-name/%s",specs[i].name);fds[i]=open(path,O_RDONLY|O_CLOEXEC);struct stat st;uint64_t capacity=0;
  if(fds[i]<0||fstat(fds[i],&st)<0||!S_ISBLK(st.st_mode)||ioctl(fds[i],BLKGETSIZE64,&capacity)<0)return die("Required physical CAS block device unavailable");
  if(capacity<specs[i].output_size||(specs[i].sparse&&capacity!=specs[i].output_size))return die("Partition capacity does not match CAS image layout");
  devices[i]=st.st_rdev;for(unsigned j=0;j<2;j++)if(devices[i]==protected_devices[j])return die("System target aliases a protected Data partition; no writes allowed");for(unsigned j=0;j<i;j++)if(devices[i]==devices[j])return die("Two partition names resolve to the same device");
 }return 0;
}
static int reopen_writable(const Spec*sp,dev_t expected){char path[160];snprintf(path,sizeof(path),"/dev/block/bootdevice/by-name/%s",sp->name);int fd=open(path,O_RDWR|O_CLOEXEC);struct stat st;uint64_t n=0;if(fd<0||fstat(fd,&st)<0||!S_ISBLK(st.st_mode)||st.st_rdev!=expected||ioctl(fd,BLKGETSIZE64,&n)<0||n<sp->output_size){if(fd>=0)close(fd);return -1;}int ro=0;if(ioctl(fd,BLKROGET,&ro)==0&&ro){int rw=0;if(ioctl(fd,BLKROSET,&rw)<0){close(fd);return -1;}}return fd;}
int main(int argc,char**argv){
 if(argc==2&&!strcmp(argv[1],"--self-test")){if(!sha_selftest())return die("SHA-256 self-test failed");const unsigned char compressed[]={120,156,115,206,207,207,81,112,118,12,6,0,11,253,2,133};unsigned char out[32];mz_ulong n=sizeof(out);if(mz_uncompress(out,&n,compressed,sizeof(compressed))!=MZ_OK||n!=8||memcmp(out,"Cool CAS",8))return die("DEFLATE self-test failed");message("Cool CAS installer SHA-256 and DEFLATE self-tests passed.");return 0;}
 if(argc<3||argc>4)return die("Usage: installer --dry-run|--verify-only|--install ROM.zip [recovery-fd]");
 int install=!strcmp(argv[1],"--install");
 int verify_all=!strcmp(argv[1],"--verify-only");
 if(!install&&!verify_all&&strcmp(argv[1],"--dry-run"))return die("Unknown installer mode");
 if(argc==4){char*end=NULL;long v=strtol(argv[3],&end,10);if(!argv[3][0]||*end||v<0||v>1024)return die("Bad Recovery output descriptor");ui=(int)v;}
 if(verify_all&&!sha_selftest())return die("SHA-256 self-test failed");
 if(install&&geteuid()!=0)return die("Recovery root is required");
 mz_zip_archive zip;memset(&zip,0,sizeof(zip));if(!mz_zip_reader_init_file(&zip,argv[2],0))return die("Cannot open ZIP/ZIP64 archive");
 unsigned entries[COUNT],found[COUNT];memset(found,0,sizeof(found));uint64_t total_output=0;
 for(unsigned i=0;i<COUNT;i++)total_output+=specs[i].output_size;
 for(mz_uint n=0;n<mz_zip_reader_get_num_files(&zip);n++){
  mz_zip_archive_file_stat st;if(!mz_zip_reader_file_stat(&zip,n,&st)){mz_zip_reader_end(&zip);return die("Invalid ZIP central directory");}
  for(unsigned i=0;i<COUNT;i++){char want[100];snprintf(want,sizeof(want),"images/%s.img",specs[i].name);if(!strcmp(st.m_filename,want)){if(++found[i]!=1||st.m_uncomp_size!=specs[i].input_size||(st.m_method!=0&&st.m_method!=8)||(st.m_bit_flag&1)){mz_zip_reader_end(&zip);return die("Duplicate, encrypted, unsupported or wrong-sized ROM image");}entries[i]=n;}}
 }
 for(unsigned i=0;i<COUNT;i++)if(found[i]!=1){mz_zip_reader_end(&zip);return die("Missing root images entry; extract/re-download the complete Hybrid ZIP");}
 int fds[COUNT];dev_t devices[COUNT];for(unsigned i=0;i<COUNT;i++)fds[i]=-1;
 if(install&&open_blocks(fds,devices)){for(unsigned i=0;i<COUNT;i++)if(fds[i]>=0)close(fds[i]);mz_zip_reader_end(&zip);return 1;}
 for(unsigned i=0;i<COUNT;i++){
  if(check_image_header(&zip,entries[i],&specs[i]))goto fail;
 }
 message(install?"Checks passed.":"ZIP entries and image headers verified.");
 if(!install){
  if(verify_all){
   for(unsigned i=0;i<COUNT;i++){
    unsigned char digest[32];char hex[65];
    if(process_image(&zip,entries[i],&specs[i],-1,1,digest,0,0))goto fail;
    hex32(digest,hex);printf("DECODED_SHA256 %s %s\n",specs[i].name,hex);
   }
  }else{
   message("Dry run passed without opening phone partitions.");
  }
  mz_zip_reader_end(&zip);return 0;
 }
 unsigned super_index=0;while(super_index<COUNT&&!specs[super_index].sparse)super_index++;if(super_index==COUNT){die("No super layout in installer");goto fail;}
 if(unmount_super_filesystems(devices[super_index])||remove_holders(devices[super_index],0))goto fail;
 for(unsigned i=0;i<COUNT;i++){close(fds[i]);fds[i]=-1;}
 uint64_t done=0;
 for(unsigned i=0;i<COUNT;i++){
  int fd=reopen_writable(&specs[i],devices[i]);if(fd<0){die("Cannot open the verified physical partition for writing");goto fail;}
  double base=(double)done/total_output;
  double span=(double)specs[i].output_size/total_output;
  message("Flashing %s...",specs[i].name);
  int result=process_image(&zip,entries[i],&specs[i],fd,0,NULL,base,span);
  int close_result=close(fd);
  if(result)goto fail;
  if(close_result<0){die("Cannot close written partition");goto fail;}
  done+=specs[i].output_size;
 }
 sync();progress(1.0);mz_zip_reader_end(&zip);return 0;
fail:
 for(unsigned i=0;i<COUNT;i++)if(fds[i]>=0)close(fds[i]);mz_zip_reader_end(&zip);return 1;
}
