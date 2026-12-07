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

// Fits v=a+b*t to points (t[i],v[i]), dropping outliers: a flat block at the
// edge of the grid (the label's pattern, at a coarse scale) dents the blob.
static void Fitline(const double *t,const double *v,int n,double *a,double *b) {
  double st,sv,stt,stv,m,r,*res=malloc(n*sizeof(double));
  int i,k,iter,*use=malloc(n*sizeof(int));
  *a=0; *b=0;
  if (!res || !use) goto done;
  for (i=0; i<n; i++) use[i]=1;
  for (iter=0; iter<4; iter++) {
    st=sv=stt=stv=0;
    for (k=i=0; i<n; i++)
      if (use[i]) {k++; st+=t[i]; sv+=v[i]; stt+=t[i]*t[i]; stv+=t[i]*v[i];}
    if (k<2 || k*stt-st*st==0) break;
    *b=(k*stv-st*sv)/(k*stt-st*st); *a=(sv-*b*st)/k;
    for (k=i=0; i<n; i++) if (use[i]) res[k++]=fabs(v[i]-*a-*b*t[i]);
    qsort(res,k,sizeof(double),Cmpdouble);
    m=fmax(1.0,2.5*res[k/2]);
    for (i=0; i<n; i++) {r=fabs(v[i]-*a-*b*t[i]); use[i]=r<=m;}
  }
done:
  free(res); free(use);
}

// Corners of the block grid in a photo: the largest blob of dense brightness
// changes (a shadow is dark but smooth, the grid is not), and its extreme
// points along both diagonals. A corner block whose pattern looks flat at this
// scale - the label, on a 600 dpi scan - leaves a dent there, so each corner
// is checked against the crossing of lines fitted to the middle 80% of the
// sides; that crossing replaces it when they disagree. Not always: the sides
// of a curved sheet bow, and the extreme point then is the true corner.
// Returns 0 if there is no such blob.
// shortcut: sides are found by scanning rows and columns, so the sheet must
// be roughly upright; a photo turned by 30 degrees or more needs a rotation
// estimate first.
static int Gridcorners(const uchar *src,int width,int height,t_point c[4]) {
  double s=fmin(1.0,1000.0/max(width,height)),la[4],lb[4],best[4],*pt,*pv;
  int w=(int)(width*s),h=(int)(height*s),r=max(2,max(w,h)/130),n=w*h;
  int i,j,x,y,k,top,area,bestarea=0,seed=0,hist[256]={0},count,limit,found=0;
  int x0=w,x1=0,y0=h,y1=0,lo,hi,np;
  t_point e[4];
  uchar *im=malloc(n),*mask=calloc(n,1);
  int *g=calloc((size_t)(w+1)*(h+1),sizeof(int)),*stack=malloc(n*sizeof(int));
  pt=malloc((w+h)*sizeof(double)); pv=malloc((w+h)*sizeof(double));
  if (!im || !mask || !g || !stack || !pt || !pv || w<64 || h<64) goto done;
  for (y=0; y<h; y++)                  // Nearest pixel: keep the dots' contrast
    for (x=0; x<w; x++)
      im[y*w+x]=src[(size_t)(int)((y+.5)/s)*width+(int)((x+.5)/s)];
  // Integral image of |dx|+|dy|, then its box average over (2r+1)^2.
  for (y=0; y<h; y++)
    for (x=0; x<w; x++) {
      int d=(x<w-1?abs(im[y*w+x+1]-im[y*w+x]):0)+(y<h-1?abs(im[(y+1)*w+x]-im[y*w+x]):0);
      g[(y+1)*(w+1)+x+1]=d+g[y*(w+1)+x+1]+g[(y+1)*(w+1)+x]-g[y*(w+1)+x]; }
  for (y=0; y<h; y++)
    for (x=0; x<w; x++) {
      int xa=max(0,x-r),xb=min(w,x+r+1),ya=max(0,y-r),yb=min(h,y+r+1);
      int sum=g[yb*(w+1)+xb]-g[ya*(w+1)+xb]-g[yb*(w+1)+xa]+g[ya*(w+1)+xa];
      im[y*w+x]=(uchar)min(255,sum/((xb-xa)*(yb-ya))/2); }
  for (i=0; i<n; i++) hist[im[i]]++;
  for (count=0,limit=255; limit>0 && (count+=hist[limit])<n/100; limit--) ;
  limit=max(4,limit/2);                // Half the 99th percentile
  for (i=0; i<n; i++) mask[i]=im[i]>=limit;
  // Largest 4-connected blob: mask 1 -> 2 for every blob, then 2 -> 3 for it.
  for (k=2; k<=3; k++)
    for (i=(k==2?0:seed); i<(k==2?n:seed+1); i++) {
      if (mask[i]!=k-1) continue;
      area=0; top=0; stack[top++]=i; mask[i]=k;
      while (top) {
        j=stack[--top]; x=j%w; y=j/w; area++;
        if (k==3) {
          double v[4]={-(x+y),x-y,x+y,y-x};    // Towards each corner
          for (int q=0; q<4; q++)
            if (area==1 || v[q]>best[q]) {best[q]=v[q]; e[q].x=x; e[q].y=y;}
          x0=min(x0,x); x1=max(x1,x); y0=min(y0,y); y1=max(y1,y); }
        if (x>0 && mask[j-1]==k-1) {mask[j-1]=k; stack[top++]=j-1;}
        if (x<w-1 && mask[j+1]==k-1) {mask[j+1]=k; stack[top++]=j+1;}
        if (y>0 && mask[j-w]==k-1) {mask[j-w]=k; stack[top++]=j-w;}
        if (y<h-1 && mask[j+w]==k-1) {mask[j+w]=k; stack[top++]=j+w;} }
      if (k==2 && area>bestarea) {bestarea=area; seed=i;} }
  if (bestarea<n/10) goto done;        // No sheet-sized grid in the picture
  // Sides: top, right, bottom, left. Top and bottom are y=a+b*x, left and
  // right x=a+b*y, each from the blob's outermost pixel along the scan line.
  for (k=0; k<4; k++) {
    int horiz=k%2==0,back=k==1 || k==2,step=back?-1:1;
    int from=back?(horiz?y1:x1):(horiz?y0:x0),to=back?(horiz?y0:x0):(horiz?y1:x1);
    lo=horiz?x0+(x1-x0)/10:y0+(y1-y0)/10; hi=horiz?x1-(x1-x0)/10:y1-(y1-y0)/10;
    for (np=0,i=lo; i<=hi; i++)
      for (j=from; j!=to+step; j+=step)
        if (mask[horiz?j*w+i:i*w+j]==3) {pt[np]=i; pv[np]=j; np++; break;}
    if (np<8) goto done;
    Fitline(pt,pv,np,la+k,lb+k); }
  // Corner of side p (y=a+b*x) and side q (x=a+b*y).
  for (k=0; k<4; k++) {
    int p=(k<2?0:2),q=(k==0||k==3?3:1);
    double d=1-lb[q]*lb[p];
    if (fabs(d)<1e-9) goto done;
    c[k].x=(la[q]+lb[q]*la[p])/d; c[k].y=la[p]+lb[p]*c[k].x;
    if (hypot(c[k].x-e[k].x,c[k].y-e[k].y)<.02*max(x1-x0,y1-y0)) c[k]=e[k];
    c[k].x=(c[k].x+.5)/s-.5; c[k].y=(c[k].y+.5)/s-.5; }
  found=1;
done:
  free(im); free(mask); free(g); free(stack); free(pt); free(pv);
  return found;
}

// Solves the 8x8 system a*x=b in place by Gaussian elimination.
static int Solve8(double a[8][9]) {
  int i,j,k,p;
  for (i=0; i<8; i++) {
    for (p=i,j=i+1; j<8; j++) if (fabs(a[j][i])>fabs(a[p][i])) p=j;
    if (fabs(a[p][i])<1e-12) return 0;
    for (k=0; k<9; k++) {double t=a[i][k]; a[i][k]=a[p][k]; a[p][k]=t;}
    for (j=0; j<8; j++) {
      if (j==i) continue;
      double f=a[j][i]/a[i][i];
      for (k=i; k<9; k++) a[j][k]-=f*a[i][k]; } }
  for (i=0; i<8; i++) a[i][8]/=a[i][i];
  return 1;
}

// A photo taken at an angle shows the grid as a trapezoid, while the decoder
// expects a parallelogram (a skewed, rotated rectangle). Maps the four grid
// corners onto a rectangle; curvature inside it is left for Rectifygrid.
// Returns a malloc'ed bitmap, or NULL when there is no grid or its corners
// already form a parallelogram, as on any scan.
uchar *Unperspective(const uchar *src,int width,int height,int *outx,int *outy) {
  t_point c[4],d[4];
  double a[8][9],wq,hq,u,v,q;
  int k,x,y,ow,oh,pad;
  uchar *out;
  if (!src || width<128 || height<128 || !Gridcorners(src,width,height,c))
    return NULL;
  wq=(hypot(c[1].x-c[0].x,c[1].y-c[0].y)+hypot(c[2].x-c[3].x,c[2].y-c[3].y))/2;
  hq=(hypot(c[3].x-c[0].x,c[3].y-c[0].y)+hypot(c[2].x-c[1].x,c[2].y-c[1].y))/2;
  // Opposite sides of a parallelogram are equal vectors. Photos here were off
  // by 9-12%; 2% is well clear of the blob's ragged edge.
  if (hypot(c[1].x-c[0].x-c[2].x+c[3].x,c[1].y-c[0].y-c[2].y+c[3].y)<.02*wq &&
    hypot(c[3].x-c[0].x-c[2].x+c[1].x,c[3].y-c[0].y-c[2].y+c[1].y)<.02*hq)
    return NULL;
  pad=(int)(fmax(wq,hq)/50);
  ow=(int)wq+2*pad; oh=(int)hq+2*pad;
  if ((uint64_t)ow*oh>150000000) return NULL;
  d[0].x=pad;    d[0].y=pad;    d[1].x=pad+wq; d[1].y=pad;
  d[2].x=pad+wq; d[2].y=pad+hq; d[3].x=pad;    d[3].y=pad+hq;
  // Homography from output to photo: x=(h0 u+h1 v+h2)/(h6 u+h7 v+1), and so on.
  for (k=0; k<4; k++) {
    double r0[9]={d[k].x,d[k].y,1,0,0,0,-c[k].x*d[k].x,-c[k].x*d[k].y,c[k].x};
    double r1[9]={0,0,0,d[k].x,d[k].y,1,-c[k].y*d[k].x,-c[k].y*d[k].y,c[k].y};
    memcpy(a[2*k],r0,sizeof(r0)); memcpy(a[2*k+1],r1,sizeof(r1)); }
  if (!Solve8(a) || (out=malloc((size_t)ow*oh))==NULL)
    return NULL;
  for (y=0; y<oh; y++)
    for (x=0; x<ow; x++) {
      u=x; v=y;
      q=a[6][8]*u+a[7][8]*v+1;
      out[(size_t)y*ow+x]=(uchar)Sample(src,width,height,
        (a[0][8]*u+a[1][8]*v+a[2][8])/q,(a[3][8]*u+a[4][8]*v+a[5][8])/q); }
  *outx=ow; *outy=oh;
  return out;
}
