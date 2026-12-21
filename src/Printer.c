////////////////////////////////////////////////////////////////////////////////
//                                                                            //
// PaperBack -- high density backups on the plain paper                       //
//                                                                            //
// Copyright (c) 2007 Oleh Yuschuk                                            //
// ollydbg at t-online de (set Subject to 'paperback' or be filtered out!)    //
//                                                                            //
//                                                                            //
// This file is part of PaperBack.                                            //
//                                                                            //
// Paperback is free software; you can redistribute it and/or modify it under //
// the terms of the GNU General Public License as published by the Free       //
// Software Foundation; either version 3 of the License, or (at your option)  //
// any later version.                                                         //
//                                                                            //
// PaperBack is distributed in the hope that it will be useful, but WITHOUT   //
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or      //
// FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for   //
// more details.                                                              //
//                                                                            //
// You should have received a copy of the GNU General Public License along    //
// with this program. If not, see <http://www.gnu.org/licenses/>.             //
//                                                                            //
//                                                                            //
//                                                                            //
////////////////////////////////////////////////////////////////////////////////


#if defined(_WIN32) || defined(__CYGWIN__)
#include <windows.h>
#elif __linux__
#include <sys/stat.h>
#endif
#include <stdlib.h>
#include <math.h>
#include "Bitmap.h"
#include "FileAttributes.h"

#include "paperbak.h"
#include "Resource.h"




// Service function, puts block of data to bitmap as a grid of 32x32 dots in
// the position with given index. Bitmap is treated as a continuous line of
// cells, where end of the line is connected to the start of the next line.
static void Drawblock(int index,t_data *block,uchar *bits,int width,int height,
  int border,int nx,int ny,int dx,int dy,int px,int py,int black
) {
  int i,j,x,y,m,n;
  uint32_t t;
  (void)ny;                            // Rows are reached by wrapping x over
                                       // the bitmap, not by counting them
  // Convert cell index into the X-Y bitmap coordinates.
  x=(index%nx)*(NDOT+3)*dx+2*dx+border;
  y=(index/nx)*(NDOT+3)*dy+2*dy+border;
  bits+=(height-y-1)*width+x;
  // Add CRC.
  block->crc=(ushort)(Crc16((uchar *)block,NDATA+sizeof(uint32_t))^0x55AA);
  // Add error correction code.
  Encode8((uchar *)block,block->ecc,127);
  // Print block. To increase the reliability of empty or half-empty blocks
  // and close-to-0 addresses, I XOR all data with 55 or AA.
  for (j=0; j<32; j++) {
    memcpy(&t,(const uchar *)block+j*sizeof(t),sizeof(t)); // block is packed
    if ((j & 1)==0)
      t^=0x55555555;
    else
      t^=0xAAAAAAAA;
    x=0;
    for (i=0; i<32; i++) {
      if (t & 1) {
        for (m=0; m<py; m++) {
          for (n=0; n<px; n++) {
            bits[x-m*width+n]=(uchar)black;
          };
        };
      };
      t>>=1;
      x+=dx;
    };
    bits-=dy*width;
  };
};



// Service function, clips regular 32x32-dot raster to bitmap in the position
// with given block coordinates (may be outside the bitmap).
static void Fillblock(int blockx,int blocky,uchar *bits,int width,int height,
  int border,int nx,int ny,int dx,int dy,int px,int py,int black
) {
  int i,j,x0,y0,x,y,m,n;
  uint32_t t;
  // Convert cell coordinates into the X-Y bitmap coordinates.
  x0=blockx*(NDOT+3)*dx+2*dx+border;
  y0=blocky*(NDOT+3)*dy+2*dy+border;
  // Print raster.
  for (j=0; j<32; j++) {
    if ((j & 1)==0)
      t=0x55555555;
    else {
      if (blocky<0 && j<=24) t=0;
      else if (blocky>=ny && j>8) t=0;
      else if (blockx<0) t=0xAA000000;
      else if (blockx>=nx) t=0x000000AA;
      else t=0xAAAAAAAA; };
    for (i=0; i<32; i++) {
      if (t & 1) {
        for (m=0; m<py; m++) {
          for (n=0; n<px; n++) {
            x=x0+i*dx+n;
            y=y0+j*dy+m;
            if (x<0 || x>=width || y<0 || y>=height)
              continue;
            bits[(height-y-1)*width+x]=(uchar)black;
          };
        };
      };
      t>>=1;
    };
  };
};



// Stops printing and cleans print descriptor.
void Stopprinting(t_printdata *print) {
  // Close input file.
  //if (print->hfile!=NULL && print->hfile!=INVALID_HANDLE_VALUE) {
  //  CloseHandle(print->hfile); print->hfile=NULL; };
  if (print->hfile != NULL) {
    fclose(print->hfile);
    print->hfile=NULL;
  }
  // Deallocate memory.
  if (print->buf!=NULL) {
    free(print->buf); 
    print->buf=NULL; 
  };
  if (print->drawbits!=NULL) {
    free(print->drawbits); 
    print->drawbits=NULL; 
  };
  // Free other resources.
  // FIXME is this needed?
  if (print->startdoc!=0) {
    print->startdoc = 0;
  };
  //  EndDoc(print->dc); print->startdoc=0; };
  //if (print->dc!=NULL) {
  //  DeleteDC(print->dc); print->dc=NULL; };
  //if (print->hfont6!=NULL && print->hfont6!=GetStockObject(SYSTEM_FONT))
  //  DeleteObject(print->hfont6);
  //print->hfont6=NULL;
  //if (print->hfont10!=NULL && print->hfont10!=GetStockObject(SYSTEM_FONT))
  //  DeleteObject(print->hfont10);
  //print->hfont10=NULL;
  //if (print->hbmp!=NULL) {
  //  DeleteObject(print->hbmp); print->hbmp=NULL; print->dibbits=NULL; };
  if (print->hpdf!=NULL) {             // Only on failure: success closes it
    fclose(print->hpdf);
    print->hpdf=NULL;
  };
  free(print->pdfxref);
  print->pdfxref=NULL;
  // Stop printing.
  print->step=0;
}



// Opens input file and allocates memory buffers.
static void Preparefiletoprint(t_printdata *print)
{
#if defined(_WIN32) || defined(__CYGWIN__)
  uint32_t l;                          // Only the Windows size call has a high half
  FILETIME created,accessed,modified;
  // Get file attributes.
  print->attributes=GetFileAttributes(print->infile);
  if (print->attributes==0xFFFFFFFF)
    print->attributes=FILE_ATTRIBUTE_NORMAL;
  // Open input file as HANDLE for equivalent of stat data
  HANDLE h = CreateFile(print->infile,GENERIC_READ,FILE_SHARE_READ,
    NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
  if (h == INVALID_HANDLE_VALUE) {
    Reporterror("Unable to open file");
    Stopprinting(print);
    return; 
  };
  // Get time of last file modification.
  GetFileTime (h, &created, &accessed, &modified);
  if (modified.dwHighDateTime==0) {
    FileTimePortable ftp;
    ftp.dwLowDateTime = created.dwLowDateTime;
    ftp.dwHighDateTime  = created.dwHighDateTime;
    print->modified=ftp;
  }
  else {
    FileTimePortable ftp;
    ftp.dwLowDateTime = modified.dwLowDateTime;
    ftp.dwHighDateTime  = modified.dwHighDateTime;
    print->modified=ftp;
  }
  // Get original (uncompressed) file size.
  DWORD highsize;
  print->origsize=GetFileSize (h, &highsize);
  l=highsize;
  CloseHandle(h);
  if (print->origsize==0 || print->origsize>MAXSIZE-SHA256_SIZE || l!=0) {
    Reporterror("Invalid file size");
    Stopprinting(print);
    return; 
  };
#elif __linux__
  // Get file attributes
  struct stat fileInfo;
  if ( stat(print->infile, &fileInfo) != 0 ) {
    Reporterror("Unable to get input file attributes");
    Stopprinting(print);
    return;
  }
  uint32_t mode = (uint32_t)fileInfo.st_mode;
  print->attributes = convertToWindowsAttributes(mode);
  // Get time of last file modification.
  print->modified = convertToFileTime(fileInfo.st_mtime);
  // Get original (uncompressed) file size.
  if (fileInfo.st_size<=0 || fileInfo.st_size>MAXSIZE-SHA256_SIZE) {
    Reporterror("Invalid file size");
    Stopprinting(print);
    return;
  }
  print->origsize = (uint32_t)fileInfo.st_size;
#endif
 
 // Open input file.
  print->hfile = fopen( print->infile, "rb" );
  if (print->hfile == NULL) {
    Reporterror("Unable to open file");
    Stopprinting(print);
    return; 
  }

  print->readsize=0;
  // Keep the on-paper 16-byte padding; the file itself is not transformed.
  // The stored data is the file, 32 bytes for its digest, and padding to
  // the next 16.
  print->bufsize=(print->origsize+SHA256_SIZE+15) & 0xFFFFFFF0;
  print->buf=(uchar *)calloc(print->bufsize,1);
  if (!print->buf) {Reporterror("Low memory");Stopprinting(print);return;}
  // Set options.
  print->printheader=pb_printheader;
  print->printborder=pb_printborder;
  print->redundancy=pb_redundancy;
  // Step finished.
  print->step++;
};



// Read the original bytes without compression or encryption.
static void Readfiledata(t_printdata *print) {
  uint32_t size=print->origsize-print->readsize;
  if(size>PACKLEN) size=PACKLEN;
  if(fread(print->buf+print->readsize,1,size,print->hfile)!=size) {
    Reporterror("Unable to read file");Stopprinting(print);return;
  }
  print->readsize+=size;
  if(print->readsize==print->origsize) print->step++;
}

static void Finishreading(t_printdata *print) {
  int status=fclose(print->hfile); print->hfile=NULL;
  if(status!=0) {Reporterror("Unable to close input file");Stopprinting(print);return;}
  print->datasize=print->bufsize;  // padded size: this is what goes on paper
  print->alignedsize=print->bufsize;
  // The digest covers the original bytes, not the padding, so it matches what
  // sha256sum reports for the input file.
  Sha256hex(print->buf,print->origsize,print->sha256);
  printf("SHA-256 %s\n",print->sha256);
  // The last 32 bytes of the stored data carry it, so a sheet found years
  // from now checks itself instead of resting on a digest someone had to
  // keep. It rides in ordinary data blocks, so ECC, CRC and the recovery
  // parity cover it like any other bytes, and it is never written out: a
  // restore writes the first origsize bytes and stops.
  // The superblock is not told. mode stays 0, so every decoder already in
  // the world restores these pages exactly as before. What marks the digest
  // is the gap datasize-origsize: 0..15 on a page without one, 32..47 with.
  for (int i=0; i<SHA256_SIZE; i++) {
    int hi=print->sha256[2*i],lo=print->sha256[2*i+1];
    hi=hi<='9'?hi-'0':hi-'a'+10;
    lo=lo<='9'?lo-'0':lo-'a'+10;
    print->buf[print->bufsize-SHA256_SIZE+i]=(uchar)(hi*16+lo); };
  print->bufcrc=Crc16(print->buf,print->alignedsize);
  print->step++;
}

// Prepares for printing. Despite its size, this routine is very quick.
static void Initializeprinting(t_printdata *print) {
  int i,dx,dy,px,py,nx,ny,width,height;
  char fil[MAXPATH],nam[MAXFILE],ext[MAXEXT];
  BITMAPINFO *pbmi;
  //SIZE extent; //For calculating header/footer space
  // Prepare superdata.
  print->superdata.addr=SUPERBLOCK;
  print->superdata.datasize=print->alignedsize;
  print->superdata.origsize=print->origsize;
  print->superdata.mode=0;
  //mask windows values, otherwise leave *nix mode data alone
  print->superdata.attributes=(uchar)(print->attributes &
    (FILE_ATTRIBUTE_READONLY|FILE_ATTRIBUTE_HIDDEN|
    FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_ARCHIVE|
    FILE_ATTRIBUTE_NORMAL));
  print->superdata.modified=print->modified;
  print->superdata.filecrc=(ushort)print->bufcrc;
  int flags = fnsplit(print->infile,NULL,NULL,nam,ext);
  if (flags & EXTENSION)
    fnmerge(fil,NULL,NULL,nam,ext);
  else
    fnmerge(fil,NULL,NULL,nam,NULL);
  // Note that name in superdata may be not null-terminated.
  printf("Encoding %s to bitmap\n", fil);
  size_t dataSize = sizeof(print->superdata.name);
  // A name too long for the label loses its middle, not its extension.
  if (strlen(fil)>=dataSize) {
    size_t e=strlen(ext),n;
    if (e>dataSize/2) e=0;             // A dot in a long sentence, not a type
    n=dataSize-1-e;
    for (i=0; i<3 && ((uchar)fil[n]&0xC0)==0x80; i++) n--; // Whole UTF-8 letters
    memcpy(fil+n,ext,e); fil[n+e]='\0';
    printf("File name is too long for the page label, shortened to %s\n",fil); };
  strncpy(print->superdata.name,fil,dataSize);
  print->superdata.name[dataSize-1] = '\0'; // ensure that later string operations don't overflow into binary data
  // If printing to paper, ask user to select printer and, if necessary, adjust
  // parameters. I do not enforce high quality or high resolution - the user is
  // the king (well, a sort of).
  if (print->outbmp[0]=='\0') {
    Reporterror("Print job creation is disabled");
    Stopprinting(print);
    return;
    //// Open standard Print dialog box.
    ////memset(&printdlg,0,sizeof(PRINTDLG));
    //printdlg.lStructSize=sizeof(PRINTDLG);
    //printdlg.hwndOwner=hwmain;
    //printdlg.hDevMode=pagesetup.hDevMode;
    //printdlg.hDevNames=pagesetup.hDevNames;
    //printdlg.hDC=NULL;                 // Returns DC
    //printdlg.Flags=PD_ALLPAGES|PD_RETURNDC|PD_NOSELECTION|PD_PRINTSETUP;
    //printdlg.nFromPage=1;              // It's hard to calculate the number of
    //printdlg.nToPage=9999;             // pages in advance.
    //printdlg.nMinPage=1;
    //printdlg.nMaxPage=9999;
    //printdlg.nCopies=1;
    //printdlg.hInstance=hinst;
    //success=PrintDlg(&printdlg);
    //// Save important information.
    //print->dc=printdlg.hDC;
    //print->frompage=printdlg.nFromPage-1;
    //print->topage=printdlg.nToPage-1;
    //// Clean up to prevent memory leaks.
    //if (pagesetup.hDevMode==NULL)
    //  pagesetup.hDevMode=printdlg.hDevMode;
    //else if (printdlg.hDevMode!=pagesetup.hDevMode)
    //  GlobalFree(printdlg.hDevMode);
    //if (pagesetup.hDevNames==NULL)
    //  pagesetup.hDevNames=printdlg.hDevNames;
    //else if (printdlg.hDevNames!=pagesetup.hDevNames)
    //  GlobalFree(printdlg.hDevNames);
    //// Analyse results.
    //if (success==0) {                  // User cancelled printing
    //  Message("",0);
    //  Stopprinting(print);
    //  return; };
    //if (print->dc==NULL) {             // Prointer DC is unavailable
    //  Reporterror("Unable to access printer");
    //  Stopprinting(print);
    //  return; };
    //// Assure that printer is capable of displaying bitmaps.
    //rastercaps=GetDeviceCaps(print->dc,RASTERCAPS);
    //if ((rastercaps & RC_DIBTODEV)==0) {
    //  Reporterror("The selected printer can't print bitmaps");
    //  Stopprinting(print);
    //  return; };
    //// Get resolution and size of print area in pixels.
    //print->ppix=GetDeviceCaps(print->dc,LOGPIXELSX);
    //print->ppiy=GetDeviceCaps(print->dc,LOGPIXELSY);
    //width=GetDeviceCaps(print->dc,HORZRES);
    //height=GetDeviceCaps(print->dc,VERTRES);
    //// Create fonts to draw title and comment. If system is unable to create
    //// any font, I get standard one. Of course, standard font will be almost
    //// invisible with printer's resolution.
    //if (print->printheader) {
    //  print->hfont6=CreateFont(print->ppiy/6,0,0,0,FW_LIGHT,0,0,0,
    //    ANSI_CHARSET,OUT_TT_PRECIS,CLIP_DEFAULT_PRECIS,
    //    PROOF_QUALITY,FF_SWISS,NULL);
    //  print->hfont10=CreateFont(print->ppiy/10,0,0,0,FW_LIGHT,0,0,0,
    //    ANSI_CHARSET,OUT_TT_PRECIS,CLIP_DEFAULT_PRECIS,
    //    PROOF_QUALITY,FF_SWISS,NULL);
    //  if (print->hfont6==NULL)
    //    print->hfont6=GetStockObject(SYSTEM_FONT);
    //  if (print->hfont10==NULL)
    //    print->hfont10=GetStockObject(SYSTEM_FONT);
    //  // Set text color (gray) and alignment (centered).
    //  SetTextColor(print->dc,RGB(128,128,128));
    //  SetTextAlign(print->dc,TA_TOP|TA_CENTER);
    //  // Calculate height of title and info lines on the paper.
    //  SelectObject(print->dc,print->hfont6);
    //  if (GetTextExtentPoint32(print->dc,"Page",4,&extent)==0)
    //    print->extratop=print->ppiy/4;
    //  else
    //    print->extratop=extent.cy+print->ppiy/16;
    //  SelectObject(print->dc,print->hfont10);
    //  if (GetTextExtentPoint32(print->dc,"Page",4,&extent)==0)
    //    print->extrabottom=print->ppiy/6;
    //  else
    //    print->extrabottom=extent.cy+print->ppiy/24;
    //  }
    //else {
    //  print->hfont6=NULL;
    //  print->hfont10=NULL;
    //  print->extratop=print->extrabottom=0; 
    //};
    //// Dots on paper are black (palette index 0 in the memory bitmap that will
    //// be created later in this subroutine).
    //print->black=0; 
  }
  // I treat printing to bitmap as a debugging feature and set some more or
  // less sound defaults.
  else {
    //print->dc=NULL;
    print->frompage=0;
    print->topage=9998;                // 0-based: page 9999 is the last -p accepts
    if (pb_resx==0 || pb_resy==0) {
      print->ppix=300; print->ppiy=300; }
    else {
      print->ppix=pb_resx; print->ppiy=pb_resy; 
    };

    //if (pagesetup.Flags & PSD_INTHOUSANDTHSOFINCHES) {
    //  width=pagesetup.ptPaperSize.x*print->ppix/1000;
    //  height=pagesetup.ptPaperSize.y*print->ppiy/1000; 
    //}
    //else if (pagesetup.Flags & PSD_INHUNDREDTHSOFMILLIMETERS) {
    //  width=pagesetup.ptPaperSize.x*print->ppix/2540;
    //  height=pagesetup.ptPaperSize.y*print->ppiy/2540; 
    //}
    //else {                             // Use default A4 size (210x292 mm)
    double sw=pb_paperwidth*print->ppix/25.4, sh=pb_paperheight*print->ppiy/25.4;
    if (!isfinite(sw) || !isfinite(sh) || sw<128 || sh<128 || sw>32768 || sh>32768 || sw*sh>268435456) {
      Reporterror("Sheet bitmap too small or too large (maximum 256 MiB)"); Stopprinting(print); return;
    }
    width=print->sheetwidth=(int)(sw+0.5);
    height=print->sheetheight=(int)(sh+0.5); 
    //};
    //print->hfont6=NULL;
    //print->hfont10=NULL;
    //print->extratop=print->extrabottom=0;
    // To simplify recognition of grid on high-contrast bitmap, dots on the
    // bitmap are dark gray.
    print->black=64; 
  };
  // Calculate page borders in the pixels of printer's resolution.
  //if (pagesetup.Flags & PSD_INTHOUSANDTHSOFINCHES) {
  //  print->borderleft=pagesetup.rtMargin.left*print->ppix/1000;
  //  print->borderright=pagesetup.rtMargin.right*print->ppix/1000;
  //  print->bordertop=pagesetup.rtMargin.top*print->ppiy/1000;
  //  print->borderbottom=pagesetup.rtMargin.bottom*print->ppiy/1000; 
  //}
  //else if (pagesetup.Flags & PSD_INHUNDREDTHSOFMILLIMETERS) {
  //  print->borderleft=pagesetup.rtMargin.left*print->ppix/2540;
  //  print->borderright=pagesetup.rtMargin.right*print->ppix/2540;
  //  print->bordertop=pagesetup.rtMargin.top*print->ppiy/2540;
  //  print->borderbottom=pagesetup.rtMargin.bottom*print->ppiy/2540; 
  //}
  //else {
  //FIXME should left border also be ppix/2
  print->borderleft=(int)(pb_margins[0]*print->ppix/25.4+0.5);
  print->borderright=(int)(pb_margins[1]*print->ppix/25.4+0.5);
  print->bordertop=(int)(pb_margins[2]*print->ppiy/25.4+0.5);
  print->borderbottom=(int)(pb_margins[3]*print->ppiy/25.4+0.5); 
  //}
  // Reserve one text band above and one below the grid. The bands cost grid
  // rows, so they exist only when the header was asked for.
  if (print->printheader)
    print->extratop=print->extrabottom=max(print->ppiy/6,9);
  else
    print->extratop=print->extrabottom=0;
  // Calculate size of printable area, in the pixels of printer's resolution.
  width-=
    print->borderleft+print->borderright;
  height-=
    print->bordertop+print->borderbottom+print->extratop+print->extrabottom;
  // Calculate data point raster (dx,dy) and size of the point (px,py) in the
  // pixels of printer's resolution. Note that pixels, at least in theory, may
  // be non-rectangular.
  dx=max((print->ppix+pb_dpi/2)/pb_dpi,2);
  px=max((dx*pb_dotpercent+50)/100,1);
  dy=max((print->ppiy+pb_dpi/2)/pb_dpi,2);
  py=max((dy*pb_dotpercent+50)/100,1);
  // Calculate width of the border around the data grid.
  if (print->printborder)
    print->border=dx*16;
  else if (print->outbmp[0]!='\0')
    print->border=25;
  else
    print->border=0;
  // Calculate the number of data blocks that fit onto the single page. Single
  // page must contain at least redundancy data blocks plus 1 recovery checksum,
  // and redundancy+1 superblocks with name and size of the data. Data and
  // recovery blocks should be placed into different columns.
  nx=(width-3-px-2*print->border)/(NDOT*dx+3*dx);
  ny=(height-py-2*print->border)/(NDOT*dy+3*dy);
  if (print->redundancy==0
    ? (nx<1 || ny<3 || nx*ny<NSUPER+1)
    : (nx<print->redundancy+1 || ny<3 || nx*ny<2*print->redundancy+2)) {
    Reporterror("Printable area is too small, reduce borders or block size");
    Stopprinting(print);
    return; };
  // Calculate final size of the bitmap where I will draw the image.
  width=(nx*(NDOT+3)*dx+px+2*print->border+3) & 0xFFFFFFFC;
  height=ny*(NDOT+3)*dy+py+2*print->border;
  // Fill in bitmap header. To simplify processing, I use 256-color bitmap
  // (1 byte per pixel).
  pbmi=(BITMAPINFO *)print->bmi;
  memset(pbmi,0,sizeof(BITMAPINFOHEADER));
  pbmi->bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
  pbmi->bmiHeader.biWidth=width;
  pbmi->bmiHeader.biHeight=height;
  pbmi->bmiHeader.biPlanes=1;
  pbmi->bmiHeader.biBitCount=8;
  pbmi->bmiHeader.biCompression=BI_RGB;
  pbmi->bmiHeader.biSizeImage=0;
  pbmi->bmiHeader.biXPelsPerMeter=0;
  pbmi->bmiHeader.biYPelsPerMeter=0;      
  pbmi->bmiHeader.biClrUsed=256;
  pbmi->bmiHeader.biClrImportant=256;
  for (i=0; i<256; i++) {
    pbmi->bmiColors[i].rgbBlue=(uchar)i;
    pbmi->bmiColors[i].rgbGreen=(uchar)i;
    pbmi->bmiColors[i].rgbRed=(uchar)i;
    pbmi->bmiColors[i].rgbReserved=0; };
  // Create bitmap. Direct drawing is faster than tens of thousands of API
  // calls.
  //if (print->outbmp[0]=='\0') {        // Print to paper
  //  print->hbmp=CreateDIBSection(print->dc,pbmi,DIB_RGB_COLORS,
  //    (void **)&(print->dibbits),NULL,0);
  //  if (print->hbmp==NULL || print->dibbits==NULL) {
  //    Reporterror("Low memory, can't print");
  //    Stopprinting(print);
  //    return;
  //  }
  //}
  if (print->outbmp[0]=='\0') {
    Reporterror("Outbmp unspecified, can not creat BMP");
    Stopprinting(print);
    return;
  }
  else {                               // Save to bitmap
    print->drawbits=(uchar *)malloc(width*height);
    if (print->drawbits==NULL) {
      Reporterror("Low memory, can't create bitmap");
      Stopprinting(print); return;
    };
  };
  // Calculate the total size of useful data, bytes, that fits onto the page.
  // For each redundancy blocks, I create one recovery block. For each chain, I
  // create one superblock that contains file name and size, plus at least one
  // superblock at the end of the page.
  if (print->redundancy==0)
    print->pagesize=(nx*ny-NSUPER)*NDATA;
  else
    print->pagesize=((nx*ny-print->redundancy-2)/(print->redundancy+1))*
      print->redundancy*NDATA;
  print->superdata.pagesize=print->pagesize;
  if ((print->datasize+print->pagesize-1)/print->pagesize >
    (uint32_t)(print->topage-print->frompage)+1) {
    Reporterror("File needs more pages than allowed, increase page size or dot density");
    Stopprinting(print);
    return; };
  // Save calculated parameters.
  print->width=width;
  print->height=height;
  print->dx=dx;
  print->dy=dy;
  print->px=px;
  print->py=py;
  print->nx=nx;
  print->ny=ny;
  // Both densities are reported as drawn, not as asked for. The cell is a whole
  // number of pixels and so is the dot inside it, so -d and -s are rounded, and
  // at a small cell -s has very few steps: with --image-dpi left at three times
  // -d the cell is 3 px, where -s 55 and -s 70 draw the same 2 px dot and -s 85
  // and -s 100 draw the same 3 px one. Printing three sheets at 55, 70 and 85 to
  // compare them gets two sheets of one dot and one of another, silently, unless
  // the numbers below are read.
  printf("Sheet: %d x %d pixels at %d DPI; actual dot density %.2f DPI; "
    "cell %dx%d px, dot %dx%d px = %d%% of the cell\n",
    print->sheetwidth,print->sheetheight,print->ppix,(double)print->ppix/dx,
    dx,dy,px,py,(px*100+dx/2)/dx);
  // Start printing.
  //if (print->outbmp[0]=='\0') {
  //  if (pagesetup.hDevNames!=NULL)
  //    pdevnames=(DEVNAMES *)GlobalLock(pagesetup.hDevNames);
  //  else
  //    pdevnames=NULL;
  //  memset(&dinfo,0,sizeof(DOCINFO));
  //  dinfo.cbSize=sizeof(DOCINFO);
  //  sprintf(jobname,"PaperBack - %.64s",print->superdata.name);
  //  dinfo.lpszDocName=jobname;
  //  if (pdevnames==NULL)
  //    dinfo.lpszOutput=NULL;
  //  else
  //    dinfo.lpszOutput=(char *)pdevnames+pdevnames->wOutputOffset;
  //  success=StartDoc(print->dc,&dinfo);
  //  if (pdevnames!=NULL)
  //    GlobalUnlock(pagesetup.hDevNames);
  //  if (success<=0) {
  //    Reporterror("Unable to print");
  //    Stopprinting(print);
  //    return; };
  //  print->startdoc=1;
  //};
  // Step finished.
  print->step++;
};

// Service function, picks one glyph size for both header lines: the largest
// that fits the band height and leaves the longer of the two lines inside the
// printable width. Sizing the lines separately would make the short one bigger.
static int Headlinescale(int band,int avail,const char *top,const char *bottom) {
  int scale=band*3/4/7;
  if (scale<1) scale=1;
  while (scale>1 && (Textwidth(top,scale)>avail || Textwidth(bottom,scale)>avail))
    scale--;
  return scale;
};

// Service function, draws one line of header text centred in a band of the
// given height. Gray text stays less prominent than the data raster: black
// glyph edges outshine the dots, and the raster search takes its threshold
// from the strongest local contrast on the sheet (experiments/NOTES.md 16).
static void Drawheadline(uchar *sheet,int stride,int sheetheight,int x0,int avail,
  int ytop,int band,const char *s,int scale
) {
  Drawtext(sheet,stride,sheetheight,
    x0+max((avail-Textwidth(s,scale))/2,0),
    ytop+max((band-7*scale)/2,0),s,scale,128);
};

// Service function, creates an output sheet. The sheet carries the same bytes
// as the input file, so it gets the same 0600 the decoder gives a restored file.
static FILE *Createsheet(const char *path) {
#ifdef __linux__
  mode_t oldmask=umask(0077);
#endif
  FILE *f=fopen(path,"wb");
#ifdef __linux__
  umask(oldmask);
  if (f!=NULL) chmod(path,0600);       // an existing page keeps its old mode otherwise
#endif
  return f;
};

// Service function, tells a PDF output name from a bitmap one.
static int Ispdf(const char *path) {
  size_t n=strlen(path);
  return n>=4 && path[n-4]=='.' && tolower((uchar)path[n-3])=='p' &&
    tolower((uchar)path[n-2])=='d' && tolower((uchar)path[n-1])=='f';
};

// Service function, PDF RunLengthDecode encoding of n bytes into out, which
// must hold 2*n+1. Returns the encoded length. The only filter a PDF reader
// has that needs no library here: a sheet shrinks from 8.7 MB raw to 0.6 MB,
// against 0.06 MB with Flate (experiments/NOTES.md 28).
static size_t Runlength(const uchar *in,size_t n,uchar *out) {
  size_t i=0,j,o=0;
  while (i<n) {
    for (j=i+1; j<n && j-i<128 && in[j]==in[i]; j++) ;
    if (j-i>=2) {                      // Repeat: 257-count, then the byte
      out[o++]=(uchar)(257-(j-i)); out[o++]=in[i]; i=j; continue; };
    // Literal up to the next pair, which is cheaper as a repeat.
    for (j=i+1; j<n && j-i<128 && !(j+1<n && in[j]==in[j+1]); j++) ;
    out[o++]=(uchar)(j-i-1);
    memcpy(out+o,in+i,j-i); o+=j-i; i=j;
  };
  out[o++]=128;                        // End of data
  return o;
};

// Service function, writes the pixels with lo<=grey<hi of a bottom-up sheet as
// one 1-bit stencil (/ImageMask) object k. A stencil has no grey edges for a
// viewer to smooth: the printer places the dots at its own resolution, and the
// scan loses fewer of them than from the bitmap (experiments/NOTES.md 27).
static int Pdfstencil(t_printdata *print,int k,const uchar *sheet,int stride,
  int lo,int hi,uchar *packed,uchar *out) {
  int x,y,w=print->sheetwidth,h=print->sheetheight,rowbytes=(w+7)/8;
  size_t n;
  for (y=0; y<h; y++) {                // PDF rows run top down
    const uchar *row=sheet+(size_t)(h-1-y)*stride;
    uchar *p=packed+(size_t)y*rowbytes;
    memset(p,0xFF,rowbytes);           // Bit 0 paints
    for (x=0; x<w; x++)
      if (row[x]>=lo && row[x]<hi) p[x>>3]&=(uchar)~(0x80>>(x&7));
  };
  n=Runlength(packed,(size_t)rowbytes*h,out);
  print->pdfxref[k]=ftell(print->hpdf);
  fprintf(print->hpdf,"%d 0 obj\n<< /Type /XObject /Subtype /Image /Width %d "
    "/Height %d /ImageMask true /Interpolate false /Filter /RunLengthDecode "
    "/Length %u >>\nstream\n",k,w,h,(unsigned)n);
  return fwrite(out,1,n,print->hpdf)==n &&
    fputs("\nendstream\nendobj\n",print->hpdf)>=0;
};

// Service function, tells whether the PDF can still be indexed: an offset in the
// cross-reference table has ten digits, and ftell() fails past 2 GiB on Windows.
static int Pdffits(FILE *f) {
  long long at=ftell(f);
  return at>=0 && at<=9999999999LL;
};

// Service function, appends one sheet to the PDF, opening it on the first page.
// Each page is four objects from 3+4*page: dots, header text, content, page.
// The page is exactly the paper size; the sheet bitmap, a pixel wider than the
// paper after rounding, is drawn at its true scale from the top left corner.
static int Pdfpage(t_printdata *print,const uchar *sheet,int stride,int npages) {
  int i,k=3+4*print->frompage,success;
  size_t bytes=(size_t)(print->sheetwidth+7)/8*print->sheetheight;
  double pw=pb_paperwidth*72/25.4,ph=pb_paperheight*72/25.4;
  double w=print->sheetwidth*72.0/print->ppix,h=print->sheetheight*72.0/print->ppiy;
  char content[256];
  uchar *packed,*out;
  if (print->hpdf==NULL) {
    print->pdfxref=calloc(3+4*npages,sizeof(long));
    if (print->pdfxref==NULL) return 0;
    print->hpdf=Createsheet(print->outbmp);
    if (print->hpdf==NULL) return 0;
    fputs("%PDF-1.4\n%\xE2\xE3\xCF\xD3\n",print->hpdf);
    print->pdfxref[1]=ftell(print->hpdf);
    fputs("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n",print->hpdf);
    print->pdfxref[2]=ftell(print->hpdf);
    fprintf(print->hpdf,"2 0 obj\n<< /Type /Pages /Count %d /Kids [",npages);
    for (i=0; i<npages; i++) fprintf(print->hpdf," %d 0 R",6+4*i);
    fputs(" ] >>\nendobj\n",print->hpdf);
  };
  packed=malloc(bytes);
  out=malloc(2*bytes+1);
  success=packed!=NULL && out!=NULL &&
    Pdfstencil(print,k,sheet,stride,0,100,packed,out) &&     // Dots, grey 64
    Pdfstencil(print,k+1,sheet,stride,100,200,packed,out);   // Text, grey 128
  free(packed); free(out);
  if (!success) return 0;
  // Dots print solid black: the grey 64 of the bitmap reads as well but prints
  // as a halftone that blotches (experiments/NOTES.md 27.4). Text keeps its grey.
  i=snprintf(content,sizeof(content),
    "q 0 g %.4f 0 0 %.4f 0 %.4f cm /D Do Q\nq 0.5020 g %.4f 0 0 %.4f 0 %.4f cm /T Do Q",
    w,h,ph-h,w,h,ph-h);
  print->pdfxref[k+2]=ftell(print->hpdf);
  fprintf(print->hpdf,"%d 0 obj\n<< /Length %d >>\nstream\n%s\nendstream\nendobj\n",
    k+2,i,content);
  print->pdfxref[k+3]=ftell(print->hpdf);
  fprintf(print->hpdf,"%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %.4f %.4f] "
    "/Resources << /XObject << /D %d 0 R /T %d 0 R >> >> /Contents %d 0 R >>\nendobj\n",
    k+3,pw,ph,k,k+1,k+2);
  // Every offset taken so far, and that of the table, is at most this one.
  if (!Pdffits(print->hpdf)) {
    Reporterror("PDF is too large; write BMP pages or split the file");
    return 0; };
  return !ferror(print->hpdf);
};

// Service function, writes the cross-reference table and closes the PDF.
static int Pdffinish(t_printdata *print,int npages) {
  int k,nobj=2+4*npages;
  long xref=ftell(print->hpdf);
  fprintf(print->hpdf,"xref\n0 %d\n0000000000 65535 f \n",nobj+1);
  for (k=1; k<=nobj; k++)
    fprintf(print->hpdf,"%010ld 00000 n \n",print->pdfxref[k]);
  fprintf(print->hpdf,"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%ld\n%%%%EOF\n",
    nobj+1,xref);
  k=!ferror(print->hpdf);
  if (fclose(print->hpdf)!=0) k=0;
  print->hpdf=NULL;
  return k;
};

// Prints one complete page or saves one bitmap.
static void Printnextpage(t_printdata *print) {
  int dx,dy,px,py,nx,ny,width,height,border,redundancy,black,ndata;
  int i,j,k,l,n,success,basex,nstring,npages,rot;
  char s[TEXTLEN],foot[TEXTLEN],ts[TEXTLEN/2];
  char drv[MAXDRIVE],dir[MAXDIR],nam[MAXFILE],ext[MAXEXT],path[MAXPATH+32];
  uchar *bits;
  uint32_t size,pagesize,offset;
  t_data block,cksum;
  //HANDLE hbmpfile;
  FILE *hbmpfile;
  BITMAPFILEHEADER bmfh;
  BITMAPINFO *pbmi;
  // Calculate offset of this page in data.
  offset=print->frompage*print->pagesize;
  if (offset>=print->datasize || print->frompage>print->topage) {
    // All requested pages are printed, finish this step.
    if (print->hpdf!=NULL &&
      !Pdffinish(print,(print->datasize+print->pagesize-1)/print->pagesize)) {
      Reporterror("Unable to save PDF");Stopprinting(print);return; };
    print->step++;
    return; 
  };
  // Report page.
  npages=(print->datasize+print->pagesize-1)/print->pagesize;
  sprintf(s,"Processing page %i of %i...",print->frompage+1,npages);
  Message(s,0);
  // Get frequently used variables.
  dx=print->dx;
  dy=print->dy;
  px=print->px;
  py=print->py;
  nx=print->nx;
  ny=print->ny;
  width=print->width;
  border=print->border;
  size=print->alignedsize;
  pagesize=print->pagesize;
  redundancy=print->redundancy;
  black=print->black;
  if (print->outbmp[0]=='\0')
    bits=print->dibbits;
  else
    bits=print->drawbits;
  // Check if we can reduce the vertical size of the table on the last page.
  // To assure reliable orientation, I request at least 3 rows.
  l=min(size-offset,pagesize);
  ndata=(l+NDATA-1)/NDATA;             // Number of pure data blocks on page
  if (redundancy==0) {
    nstring=0;
    n=ndata+NSUPER; }                  // Total number of blocks to print
  else {
    nstring=                           // Number of groups (length of string)
      (ndata+redundancy-1)/redundancy;
    n=(nstring+1)*(redundancy+1)+1; }  // Total number of blocks to print
  n=max((n+nx-1)/nx,3);                // Number of rows (at least 3)
  if (ny>n) ny=n;
  height=ny*(NDOT+3)*dy+py+2*border;
  // Initialize bitmap to all white.
  memset(bits,255,height*width);
  // Draw vertical grid lines.
  for (i=0; i<=nx; i++) {
    if (print->printborder) {
      basex=i*(NDOT+3)*dx+border;
      for (j=0; j<ny*(NDOT+3)*dy+py+2*border; j++,basex+=width) {
        for (k=0; k<px; k++) bits[basex+k]=0;
      }; 
    }
    else {
      basex=i*(NDOT+3)*dx+width*border+border;
      for (j=0; j<ny*(NDOT+3)*dy; j++,basex+=width) {
        for (k=0; k<px; k++) bits[basex+k]=0;
      };
    };
  };
  // Draw horizontal grid lines.
  for (j=0; j<=ny; j++) {
    if (print->printborder) {
      for (k=0; k<py; k++) {
        memset(bits+(j*(NDOT+3)*dy+k+border)*width,0,width);
      }; 
    }
    else {
      for (k=0; k<py; k++) {
        memset(bits+(j*(NDOT+3)*dy+k+border)*width+border,0,
            nx*(NDOT+3)*dx+px);
      };
    };
  };
  // Fill borders with regular raster.
  if (print->printborder) {
    for (j=-1; j<=ny; j++) {
      Fillblock(-1,j,bits,width,height,border,nx,ny,dx,dy,px,py,black);
      Fillblock(nx,j,bits,width,height,border,nx,ny,dx,dy,px,py,black); 
    };
    for (i=0; i<nx; i++) {
      Fillblock(i,-1,bits,width,height,border,nx,ny,dx,dy,px,py,black);
      Fillblock(i,ny,bits,width,height,border,nx,ny,dx,dy,px,py,black);
    };
  };
  // Update superblock.
  print->superdata.page=
    (ushort)(print->frompage+1);       // Page number is 1-based
  // Without recovery blocks there are no strings to head, so the labels are
  // spread down the page and the data fills what is left. A data block's
  // address carries zero in its top nibble, which is what a data block has
  // always carried, so the decoder needs nothing new for this: Finishpage
  // simply never finds a group to repair.
  if (redundancy==0) {
    l=nx*ny/NSUPER;
    if (l<1) l=1;
    for (k=0,i=0,j=0; k<nx*ny; k++) {
      if ((j<NSUPER && k%l==0) || i>=ndata) {
        if (k%l==0) j++;
        Drawblock(k,(t_data *)&print->superdata,
            bits,width,height,border,nx,ny,dx,dy,px,py,black);
        continue; };
      block.addr=offset;
      if (offset<size) {
        n=size-offset;
        if (n>NDATA) n=NDATA;
        memcpy(block.data,print->buf+offset,n); }
      else
        n=0;
      while (n<NDATA)
        block.data[n++]=0;            // Bytes beyond the data are set to 0
      Drawblock(k,&block,bits,width,height,border,nx,ny,dx,dy,px,py,black);
      offset+=NDATA;
      i++;
    };
  }
  else {
  // First block in every string (including redundancy string) is a superblock.
  // To improve redundancy, I avoid placing blocks belonging to the same group
  // in the same column (consider damaged diode in laser printer).
  for (j=0; j<=redundancy; j++) {
    k=j*(nstring+1);
    if (nstring+1>=nx)
      k+=(nx/(redundancy+1)*j-k%nx+nx)%nx;
    Drawblock(k,(t_data *)&print->superdata,
        bits,width,height,border,nx,ny,dx,dy,px,py,black); 
  };
  // Now the most important part - encode and draw data, group by group!
  for (i=0; i<nstring; i++) {
    // Prepare redundancy block.
    cksum.addr=offset ^ ((uint32_t)redundancy<<28);
    memset(cksum.data,0xFF,NDATA);
    // Process data group.
    for (j=0; j<redundancy; j++) {
      // Fill block with data.
      block.addr=offset;
      if (offset<size) {
        l=size-offset;
        if (l>NDATA) l=NDATA;
        memcpy(block.data,print->buf+offset,l); 
      }
      else
        l=0;
      // Bytes beyond the data are set to 0.
      while (l<NDATA)
        block.data[l++]=0;
      // Update redundancy block.
      for (l=0; l<NDATA; l++) cksum.data[l]^=block.data[l];
      // Find cell where block will be placed on the paper. The first block in
      // every string is the superblock.
      k=j*(nstring+1);
      if (nstring+1<nx)
        k+=i+1;
      else {
        // Optimal shift between the first columns of the strings is
        // nx/(redundancy+1). Next line calculates how I must rotate the j-th
        // string. Best understandable after two bottles of Weissbier.
        rot=(nx/(redundancy+1)*j-k%nx+nx)%nx;
        k+=(i+1+rot)%(nstring+1); };
      Drawblock(k,&block,bits,width,height,border,nx,ny,dx,dy,px,py,black);
      offset+=NDATA;
    };
    // Process redundancy block in the similar way.
    k=redundancy*(nstring+1);
    if (nstring+1<nx)
      k+=i+1;
    else {
      rot=(nx/(redundancy+1)*redundancy-k%nx+nx)%nx;
      k+=(i+1+rot)%(nstring+1); 
    };
    Drawblock(k,&cksum,bits,width,height,border,nx,ny,dx,dy,px,py,black);
  };
  // Print superblock in all remaining cells.
  for (k=(nstring+1)*(redundancy+1); k<nx*ny; k++) {
    Drawblock(k,(t_data *)&print->superdata,
        bits,width,height,border,nx,ny,dx,dy,px,py,black); 
  };
  };
  // When printing to paper, print title at the top of the page and info text
  // at the bottom.
  if (print->outbmp[0]=='\0') {
    ////FIXME add header/footer to bmp output
    //if (print->printheader) {
    //  // Print title at the top of the page.
    //  Filetimetotext(&print->modified,ts,sizeof(ts));
    //  n=sprintf(s,"%.64s [%s, %i bytes] - page %i of %i",
    //    print->superdata.name,ts,print->origsize,print->frompage+1,npages);
    //  SelectObject(print->dc,print->hfont6);
    //  TextOut(print->dc,print->borderleft+width/2,print->bordertop,s,n);
    //  // Print info at the bottom of the page.
    //  n=sprintf(s,"Recommended scanner resolution %i dots per inch",
    //    max(print->ppix*3/dx,print->ppiy*3/dy));
    //  SelectObject(print->dc,print->hfont10);
    //  TextOut(print->dc,
    //    print->borderleft+width/2,
    //    print->bordertop+print->extratop+height+print->ppiy/24,s,n);
    //  ;
    //};
    //// Transfer bitmap to paper and send page to printer.
    //SetDIBitsToDevice(print->dc,
    //  print->borderleft,print->bordertop+print->extratop,
    //  width,height,0,0,0,height,bits,
    //  (BITMAPINFO *)print->bmi,DIB_RGB_COLORS);
    //EndPage(print->dc); 
  }
  else {
    // Save bitmap to file, or add the page to the PDF. First, get file name.
    int pdf=Ispdf(print->outbmp);
    fnsplit(print->outbmp,drv,dir,nam,ext);
    if (ext[0]=='\0') strcpy(ext,".bmp");
    if (npages>1)
      n=snprintf(path,sizeof(path),"%s%s%s_%04i%s",drv,dir,nam,
        print->frompage+1,ext);
    else
      n=snprintf(path,sizeof(path),"%s%s%s%s",drv,dir,nam,ext);
    if (n<0 || n>=(int)sizeof(path)) {
      Reporterror("Page name too long");Stopprinting(print);return; };
    if (Samefile(pdf?print->outbmp:path,print->infile)) {
      Reporterror("Output would overwrite the input file; choose another -o");
      Stopprinting(print);return; };
    // Copy the grid onto a full white sheet, preserving physical margins.
    int stride=(print->sheetwidth+3)&~3;
    size_t bytes=(size_t)stride*print->sheetheight;
    uchar *sheet=malloc(bytes);
    if(!sheet) {Reporterror("Low memory");Stopprinting(print);return;}
    memset(sheet,255,bytes);
    int gridtop=print->bordertop+print->extratop;
    int bottom=print->sheetheight-gridtop-height;
    for(int row=0;row<height;row++)
      memcpy(sheet+(size_t)(bottom+row)*stride+print->borderleft,bits+(size_t)row*width,width);
    if (print->printheader) {
      int avail=print->sheetwidth-print->borderleft-print->borderright;
      time_t mt=convertToPosixTime(print->modified);
      struct tm *gm=gmtime(&mt);
      if (gm==NULL || strftime(ts,sizeof(ts),"%Y-%m-%d %H:%M UTC",gm)==0)
        strcpy(ts,"date unknown");
      snprintf(s,sizeof(s),"%.64s   %s   %u bytes   page %i of %i",
        print->superdata.name,ts,print->origsize,print->frompage+1,npages);
      snprintf(foot,sizeof(foot),"sha256 %s   scan at %i dpi or more",
        print->sha256,max(print->ppix*3/dx,print->ppiy*3/dy));
      k=Headlinescale(print->extratop,avail,s,foot);
      Drawheadline(sheet,stride,print->sheetheight,print->borderleft,avail,
        print->bordertop,print->extratop,s,k);
      // The footer follows the actual grid instead of sitting at the bottom
      // margin, so a short page leaves no blank band for the raster search to
      // centre on. 1.20 placed it the same way (experiments/NOTES.md 16).
      Drawheadline(sheet,stride,print->sheetheight,print->borderleft,avail,
        gridtop+height,
        print->extrabottom,foot,k);
    };
    if (pdf) {
      success=Pdfpage(print,sheet,stride,npages);
      free(sheet);
      if(!success) {Reporterror("Unable to save PDF");Stopprinting(print);return;}
      print->frompage++;
      return;
    };
    hbmpfile=Createsheet(path);
    if (hbmpfile==NULL) {
      free(sheet);Reporterror("Unable to create bitmap file");Stopprinting(print);return; };
    n=sizeof(BITMAPINFOHEADER)+256*sizeof(RGBQUAD);
    memset(&bmfh,0,sizeof(bmfh));
    bmfh.bfType=CHAR_BM; bmfh.bfSize=sizeof(bmfh)+n+bytes;
    bmfh.bfOffBits=sizeof(bmfh)+n;
    pbmi=(BITMAPINFO *)print->bmi;
    pbmi->bmiHeader.biWidth=print->sheetwidth;
    pbmi->bmiHeader.biHeight=print->sheetheight;
    pbmi->bmiHeader.biSizeImage=bytes;
    pbmi->bmiHeader.biXPelsPerMeter=(print->ppix*10000+127)/254;
    pbmi->bmiHeader.biYPelsPerMeter=(print->ppiy*10000+127)/254;
    success=fwrite(&bmfh,1,sizeof(bmfh),hbmpfile)==sizeof(bmfh) &&
      fwrite(pbmi,1,n,hbmpfile)==(size_t)n && fwrite(sheet,1,bytes,hbmpfile)==bytes;
    if(fclose(hbmpfile)!=0) success=0;
    free(sheet);
    if(!success) {Reporterror("Unable to save bitmap");Stopprinting(print);return;}
    // Page printed, proceed with next.
    print->frompage++;
  };
}


// Prints data or saves it to bitmaps page by page.
void Nextdataprintingstep(t_printdata *print) {
  switch (print->step) {
    case 0:                            // Printer idle
      return;
    case 1:                            // Open file and allocate buffers
      Preparefiletoprint(print);
      break;
    case 2:                            // Read next piece of data
      Readfiledata(print);
      break;
    case 3:                            // Close input and calculate CRC
      Finishreading(print);
      break;
    case 4:
      Initializeprinting(print);
      break;
    case 5:
      Printnextpage(print);
      break;
    case 6:
      Stopprinting(print);
      Message("",0);
      break;
    default: break;                    // Internal error
  };
  //if (print->step==0) Updatebuttons(); // Right or wrong, decoding finished
};

// Sends specified file to printer (bmp=NULL) or to bitmap file.
void Printfile(const char *path, const char *bmp) {
  // Stop printing of previous file, if any.
  Stopprinting(&pb_printdata);
  // Prepare descriptor.
  memset(&pb_printdata,0,sizeof(pb_printdata));
  strncpy(pb_printdata.infile,path,MAXPATH-1); 
  if (bmp!=NULL)
    strncpy(pb_printdata.outbmp,bmp,MAXPATH-1);
  // Start printing.
  pb_printdata.step=1;
  //Updatebuttons(); 
};

