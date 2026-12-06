// Local correction of a curved or photographed sheet, ported to C from
// paperbak_rectify.cpp of Paper A4 1.2 (GNU GPL v3). Grid lines are found in
// projections of the whole bitmap, every intersection is tracked to its own
// ridge, and each block cell is resampled on its own into a flat bitmap at 4
// pixels per dot. It only moves pixels: block ECC and CRC still decide what is
// read. Needs the sheet roughly upright - a skew of 0.4 degrees already smears
// the projections - so it is a second pass, never the first.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "paperbak.h"

typedef struct { double x,y; } t_point;

static double Sample(const uchar *im,int w,int h,double x,double y) {
  if (x<0 || y<0 || x>=w-1 || y>=h-1) return 255;
  int xx=(int)x,yy=(int)y;
  double a=x-xx,b=y-yy;
  const uchar *p=im+(size_t)yy*w+xx;
  return (p[0]*(1-a)+p[1]*a)*(1-b)+(p[w]*(1-a)+p[w+1]*a)*b;
}

static int Cmpdouble(const void *a,const void *b) {
  double x=*(const double *)a,y=*(const double *)b;
  return x<y?-1:x>y;
}

// The centroid of the strongest peak near a predicted grid line, or -1.
static double Nextline(const double *proj,int n,double predicted,double step,
  double base,double minimum) {
  int i,a,b,peak,lo=(int)floor(predicted-step*.22),hi=(int)ceil(predicted+step*.22);
  double threshold,sw=0,sx=0,v;
  if (lo<2) lo=2;
  if (hi>n-3) hi=n-3;
  if (predicted<2 || predicted>n-3 || lo>hi) return -1;
  for (peak=lo,i=lo+1; i<=hi; i++) if (proj[i]>proj[peak]) peak=i;
  if (proj[peak]<minimum) return -1;
  threshold=base+(proj[peak]-base)*.65;
  a=b=peak;
  while (a>lo && proj[a-1]>threshold) a--;
  while (b<hi && proj[b+1]>threshold) b++;
  for (i=a; i<=b; i++) {v=fmax(0,proj[i]-threshold); sw+=v; sx+=v*i;}
  return sw>0?sx/sw:peak;
}

// Grid line positions along a projection; best[] holds n+300 entries. Returns
// their number, 0 if no periodic run of at least four lines is found.
static int Linepeaks(const double *proj,int n,double fraction,double *best) {
  double *sorted=malloc(n*sizeof(double)),*out=malloc(n*sizeof(double));
  double *gaps=malloc(n*sizeof(double)),*b=best+150;
  double base,top,threshold,step=0,weight,moment,v,x;
  int i,k,start,nout=0,ngap=0,bs=0,bn=0,cs=0,cn=1,lo,hi,result=0;
  if (!sorted || !out || !gaps || n<8) goto done;
  memcpy(sorted,proj,n*sizeof(double));
  qsort(sorted,n,sizeof(double),Cmpdouble);
  base=sorted[n*2/3]; top=sorted[n-1]; threshold=base+fraction*(top-base);
  for (i=2; i<n-2;) {
    if (proj[i]<threshold) {i++; continue;}
    weight=moment=0; start=i;
    while (i<n-2 && proj[i]>=threshold) {
      v=proj[i]-threshold+1; weight+=v; moment+=v*i; i++; }
    if (weight>0 && i-start>=1) out[nout++]=moment/weight;
  }
  if (nout<4) goto done;
  for (i=1; i<nout; i++) if (out[i]-out[i-1]>=15) gaps[ngap++]=out[i]-out[i-1];
  if (ngap) {qsort(gaps,ngap,sizeof(double),Cmpdouble); step=gaps[ngap/2];}
  if (step<15) goto done;
  // Longest run of lines at the median step.
  for (i=1; i<nout; i++) {
    double gap=out[i]-out[i-1];
    if (gap>step*.78 && gap<step*1.23) cn++;
    else {
      if (cn>bn) {bs=cs; bn=cn;}
      cs=i; cn=1; }
  }
  if (cn>bn) {bs=cs; bn=cn;}
  if (bn<4) goto done;
  // A curved line spreads its projection over several pixels and can fall
  // below the threshold. Extend the run with a weaker one, searching only near
  // the predicted next line.
  memcpy(b,out+bs,bn*sizeof(double));
  lo=0; hi=bn;
  for (k=0; k<150; k++) {
    x=Nextline(proj,n,b[lo]-step,step,base,base+.12*(top-base));
    if (x<0) break;
    b[--lo]=x; }
  for (k=0; k<150; k++) {
    x=Nextline(proj,n,b[hi-1]+step,step,base,base+.12*(top-base));
    if (x<0) break;
    b[hi++]=x; }
  memmove(best,b+lo,(hi-lo)*sizeof(double));
  result=hi-lo;
done:
  free(sorted); free(out); free(gaps);
  return result;
}

// Centroid of the darkest ridge across `center`, averaged over `reach` along it.
static double Ridge(const uchar *im,int w,int h,int vertical,double center,
  double across,double radius,double reach) {
  double scores[512],s,base,threshold,sw=0,sx=0,v;
  int a,b,i,peak,n;
  int start=max(1,(int)floor(center-radius));
  int end=min((vertical?w:h)-2,(int)ceil(center+radius));
  int lo=max(1,(int)floor(across-reach));
  int hi=min((vertical?h:w)-2,(int)ceil(across+reach));
  n=end-start+1;
  if (n<1 || n>512 || lo>=hi) return center;
  for (a=start; a<=end; a++) {
    for (s=0,b=lo; b<=hi; b++)
      s+=255-im[vertical?(size_t)b*w+a:(size_t)a*w+b];
    scores[a-start]=s/(hi-lo+1); }
  for (peak=0,base=scores[0],i=1; i<n; i++) {
    if (scores[i]>scores[peak]) peak=i;
    if (scores[i]<base) base=scores[i]; }
  threshold=base+(scores[peak]-base)*.65;
  a=b=peak;
  while (a>0 && scores[a-1]>threshold) a--;
  while (b+1<n && scores[b+1]>threshold) b++;
  for (i=a; i<=b; i++) {v=fmax(0,scores[i]-threshold); sw+=v; sx+=v*(start+i);}
  return sw>0?sx/sw:center;
}

// Returns a malloc'ed flat bitmap of the grid with its size, or NULL when no
// grid of 3..100 columns by 3..150 rows is found.
uchar *Rectifygrid(const uchar *src,int width,int height,int *outx,int *outy) {
  enum { PITCH=4, CELL=35*PITCH, PAD=20 };  // A block is 35 dots apart
  double scale,dx,dy,x,y,u,v,*hp=NULL,*vp=NULL,*xs=NULL,*ys=NULL;
  int w,h,i,j,xx,yy,iter,inset,nxs,nys,cols,rows,y0,y1,ow,oh,rw,rh;
  uchar *im=NULL,*out=NULL;
  t_point *points=NULL;
  if (!src || width<128 || height<128) return NULL;
  scale=fmin(1.0,3000.0/max(width,height));
  w=(int)(width*scale); h=(int)(height*scale);
  im=malloc((size_t)w*h); hp=calloc(h,sizeof(double)); vp=calloc(w,sizeof(double));
  xs=malloc((w+300)*sizeof(double)); ys=malloc((h+300)*sizeof(double));
  if (!im || !hp || !vp || !xs || !ys) goto done;
  for (yy=0; yy<h; yy++)
    for (xx=0; xx<w; xx++)
      im[(size_t)yy*w+xx]=(uchar)Sample(src,width,height,
        (xx+.5)/scale-.5,(yy+.5)/scale-.5);
  inset=max(2,w/50);
  for (yy=0; yy<h; yy++) {
    for (xx=inset; xx<w-inset; xx++) hp[yy]+=255-im[(size_t)yy*w+xx];
    hp[yy]/=w-2*inset; }
  nys=Linepeaks(hp,h,.37,ys);
  if (nys<4 || nys>151) goto done;
  y0=max(0,(int)ys[0]); y1=min(h-1,(int)ys[nys-1]);
  for (yy=y0; yy<=y1; yy++)
    for (xx=0; xx<w; xx++) vp[xx]+=255-im[(size_t)yy*w+xx];
  for (xx=0; xx<w; xx++) vp[xx]/=y1-y0+1;
  nxs=Linepeaks(vp,w,.37,xs);
  if (nxs<4 || nxs>101) goto done;
  cols=nxs-1; rows=nys-1;
  dx=(xs[cols]-xs[0])/cols; dy=(ys[rows]-ys[0])/rows;
  if (dx<35 || dy<35 || dx>dy*2 || dy>dx*2) goto done;
  points=malloc((size_t)nxs*nys*sizeof(t_point));
  if (!points) goto done;
  for (j=0; j<=rows; j++)
    for (i=0; i<=cols; i++) {
      x=xs[i]; y=ys[j];
      for (iter=0; iter<2; iter++) {
        x=Ridge(im,w,h,1,x,y,dx*.10,dy*.32);
        y=Ridge(im,w,h,0,y,x,dy*.10,dx*.32); }
      points[j*nxs+i].x=(x+.5)/scale-.5;
      points[j*nxs+i].y=(y+.5)/scale-.5; }
  ow=cols*CELL+PITCH+2*PAD; oh=rows*CELL+PITCH+2*PAD;
  if ((uint64_t)ow*oh>150000000) goto done;
  out=malloc((size_t)ow*oh);
  if (!out) goto done;
  memset(out,255,(size_t)ow*oh);
  for (j=0; j<rows; j++)
    for (i=0; i<cols; i++) {
      const t_point *a=points+j*nxs+i,*b=a+1,*c=a+nxs,*d=c+1;
      rw=CELL+(i==cols-1?PITCH:0); rh=CELL+(j==rows-1?PITCH:0);
      for (yy=0; yy<rh; yy++)
        for (xx=0; xx<rw; xx++) {
          u=(xx+.5-PITCH*.5)/CELL; v=(yy+.5-PITCH*.5)/CELL;
          x=(a->x*(1-u)+b->x*u)*(1-v)+(c->x*(1-u)+d->x*u)*v;
          y=(a->y*(1-u)+b->y*u)*(1-v)+(c->y*(1-u)+d->y*u)*v;
          out[(size_t)(PAD+j*CELL+yy)*ow+PAD+i*CELL+xx]=
            (uchar)Sample(src,width,height,x,y); }
    }
  *outx=ow; *outy=oh;
done:
  free(im); free(hp); free(vp); free(xs); free(ys); free(points);
  return out;
}
