#include <gui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HISTORY=384, COLUMNS=460, LINE_HEIGHT=23, CELL=9, PIPE_BYTES=4096 };
typedef struct { uint32_t cp; uint8_t fg,bg; } Cell;
static Cell history[HISTORY][COLUMNS];
static const Color palette[]={INK,0xa4262c,0x176b34,0x795500,0x1559a0,0x813b86,0x00646e,0x555555,
    0x505050,0xb52228,0x167239,0x815a00,ACCENT,0x804294,ACCENT,0x393939,WHITE};
static Window win;
static int first,rows=1,row,col,offset,fg,bg=16,columns,visible;
static int shell_pid,shell_in=-1,shell_out=-1;
static size_t backlog; /* bytes sent to the shell since it last printed something */
static char edit[510],escape_seq[40],utf[5];
static int escape_len,parser,utf_len,utf_need;
static size_t caret;
static bool bold;
static const char *failure;

static void clear_screen(void) {
    memset(history,0,sizeof(history)); first=row=col=offset=0; rows=1;
}
static void newline(void) {
    col=0;
    if (row+1<rows) { row++; return; }
    if (rows==HISTORY) first=(first+1)%HISTORY;
    else rows++;
    row=rows-1;
    memset(history[(first+row)%HISTORY],0,sizeof(history[0]));
    if (offset) offset=min_i(rows-1,offset+1);
}
static void put_cp(uint32_t cp) {
    if (col>=columns) newline();
    Cell *c=&history[(first+row)%HISTORY][col++];
    *c=(Cell){cp,bold && fg<8?fg+8:fg,bg};
}
static void sgr(int v) {
    if (!v) { fg=0; bg=16; bold=false; }
    else if (v==1) bold=true;
    else if (v==22) bold=false;
    else if (v>=30 && v<=37) fg=v-30;
    else if (v>=90 && v<=97) fg=v-90+8;
    else if (v==39) fg=0;
    else if (v==49) bg=16;
    else if (v>=40 && v<=47) bg=v-40;
    else if (v>=100 && v<=107) bg=v-100+8;
}
static void feed(unsigned char byte) {
    if (parser==1) { parser=byte=='['?2:0; escape_len=0; return; }
    if (parser==2) {
        if ((byte>='0' && byte<='9') || byte==';') {
            if (escape_len<(int)sizeof(escape_seq)-1) escape_seq[escape_len++]=byte;
            return;
        }
        escape_seq[escape_len]=0; parser=0;
        if (byte=='H') { row=max_i(0,rows-visible); col=0; }
        else if (byte=='J' && !strcmp(escape_seq,"2")) clear_screen();
        else if (byte=='m') {
            int v=0;
            for (int i=0;i<=escape_len;i++) {
                if (!escape_seq[i] || escape_seq[i]==';') { sgr(v); v=0; }
                else v=min_i(10000,v*10+escape_seq[i]-'0');
            }
        }
        return;
    }
    if (utf_len) {
        if ((byte&0xc0)==0x80) {
            utf[utf_len++]=byte;
            if (utf_len==utf_need) {
                utf[utf_len]=0; const char *p=utf;
                put_cp(utf8_next(&p)); utf_len=0;
            }
            return;
        }
        put_cp(0xfffd); utf_len=0;
    }
    switch (byte) {
    case 27: parser=1; return;
    case '\n': newline(); return;
    case '\r': col=0; return;
    case '\b': col=max_i(0,col-1); return;
    case '\t': {
        int n=8-col%8;
        while (n--) put_cp(' ');
        return;
    }
    default: break;
    }
    if (byte>=0xc2 && byte<=0xf4) {
        utf_need=byte<0xe0?2:byte<0xf0?3:4;
        utf[0]=byte; utf_len=1;
    } else if (byte>=32 && byte!=127) put_cp(byte<128?byte:0xfffd);
}

static void draw(void) {
    Canvas c=window_buffer(&win);
    columns=clamp_i((c.w-32)/CELL,1,COLUMNS); visible=max_i(1,(c.h-20)/LINE_HEIGHT);
    int end_col=col;
    for (const char *p=edit;*p;) {
        uint32_t cp=utf8_next(&p);
        end_col+=cp=='\t' ? 8-(end_col%columns)%8 : 1;
    }
    int end=max_i(rows,row+1+end_col/columns);
    offset=clamp_i(offset,0,end-visible);
    int top=max_i(0,end-visible-offset);
    fill(c,c.clip,WHITE);
    if (failure) text(c,16,32,BODY,0xa4262c,failure);
    else {
        for (int i=top;i<min_i(rows,top+visible);i++) {
            int y=10+(i-top)*LINE_HEIGHT;
            Cell *cells=history[(first+i)%HISTORY];
            for (int j=0;j<columns;j++) if (cells[j].cp) {
                Cell a=cells[j];
                int x=16+j*CELL;
                Color ink=palette[a.fg];
                if (a.bg!=16) {
                    fill(c,BOX(x,y,CELL,LINE_HEIGHT),palette[a.bg]);
                    ink=WHITE;
                }
                glyph(c,x,y+16,MONO,ink,a.cp);
            }
        }
        int x=col, y=row;
        const char *p=edit;
        for (;;) {
            if (x>=columns) { y+=x/columns; x%=columns; }
            int px=16+x*CELL,py=10+(y-top)*LINE_HEIGHT;
            bool cursor=(size_t)(p-edit)==caret && win.focused;
            if (cursor) fill(c,BOX(px,py+2,2,17),ACCENT);
            if (!*p) break;
            uint32_t cp=utf8_next(&p);
            if (cp=='\t') x+=8-x%8;
            else { glyph(c,px,py+16,MONO,INK,cp); x++; }
        }
        Scroll sc={top,end,visible};
        scrollbar(c,BOX(c.w-6,8,3,c.h-16),sc);
    }
    window_present(&win,c.clip);
}
static void stop_child(int pid) {
    if (pid>0) { int status; kill(pid); waitpid(pid,&status); }
}
static bool start_shell(void) {
    int in[2],out[2];
    if (pipe(in)<0) return false;
    if (pipe(out)<0) { close(in[0]); close(in[1]); return false; }
    const char *shell[]={"Sistem:/Programlar/sh","--pipes",NULL};
    shell_pid=spawn_fds(shell[0],shell,(int[]){in[0],out[1],out[1]});
    /* The shell holds its own ends now; keeping ours would stop the pipes from ever reporting EOF. */
    close(in[0]); close(out[1]);
    if (shell_pid<=0) { close(in[1]); close(out[0]); return false; }
    shell_in=in[1]; shell_out=out[0];
    return true;
}
static bool input(const GuiEvent *e) {
    const struct prizma_input_event *k=&e->p.key;
    if (!k->pressed || failure) return false;
    offset=0;
    size_t len=strlen(edit);
    size_t prev=caret,next=caret;
    if (prev) {
        do { prev--; } while (prev && ((unsigned char)edit[prev]&0xc0)==0x80);
    }
    if (edit[next]) {
        const char *p=edit+caret;
        utf8_next(&p);
        next=p-edit;
    }
    if ((k->modifiers&PRIZMA_MOD_CTRL) && k->keycode==0x2e) { edit[0]=0; caret=0; return true; }
    if ((k->modifiers&PRIZMA_MOD_CTRL) && k->keycode==0x26) { clear_screen(); return true; }
    /* Ctrl+Shift+V pastes (Ctrl+V alone is a control character in terminals). */
    if ((k->modifiers&PRIZMA_MOD_CTRL) && (k->modifiers&PRIZMA_MOD_SHIFT) && k->keycode==0x2f) {
        clipboard_get(&win);
        return false;
    }
    switch (k->keycode) {
    case PRIZMA_KEY_LEFT: caret=prev; break;
    case PRIZMA_KEY_RIGHT: caret=next; break;
    case PRIZMA_KEY_HOME: caret=0; break;
    case PRIZMA_KEY_END: caret=len; break;
    case PRIZMA_KEY_DELETE: memmove(edit+caret,edit+next,len-next+1); break;
    case PRIZMA_KEY_BACKSPACE:
        memmove(edit+prev,edit+caret,len-caret+1);
        caret=prev;
        break;
    case PRIZMA_KEY_ENTER: {
        /* Writing to a full pipe would block the window, so a line waits while the shell has a backlog. */
        if (backlog+len+1>PIPE_BYTES) return false;
        edit[len]='\n';
        int rc=write_all(shell_in,edit,len+1);
        edit[len]=0;
        if (rc<0) { failure="Kabuk girdisi kapandı"; break; }
        backlog+=len+1;
        for (size_t i=0;i<len;i++) feed(edit[i]);
        feed('\n');
        edit[0]=0; caret=0;
        break;
    }
    default: {
        const char *insert=k->keycode==PRIZMA_KEY_TAB?"\t":k->text;
        size_t n=strlen(insert);
        if (!n || (k->keycode!=PRIZMA_KEY_TAB && (unsigned char)*insert<32) || len+n>=sizeof(edit))
            return false;
        memmove(edit+caret+n,edit+caret,len-caret+1);
        memcpy(edit+caret,insert,n);
        caret+=n;
    }
    }
    return true;
}
/* Reacts to one event; true when the window needs to be drawn again. */
static bool handle(const GuiEvent *e) {
    if (invoked(e,"clear") || picked(e,"clear")) clear_screen();
    else if (picked(e,"paste")) clipboard_get(&win);
    else if (picked(e,"copy_line")) clipboard_set(&win,edit,strlen(edit));
    else if (right_clicked(e,win.surface.clip)) {
        Menu m;
        menu_begin(&m);
        menu_add(&m,"paste","Yapıştır",0);
        menu_add(&m,"copy_line","Yazılan satırı kopyala",edit[0]?0:MENU_DISABLED);
        menu_add(&m,"clear","Ekranı temizle",MENU_SEPARATOR);
        menu_show(&win,&m,e->p.mouse.x,e->p.mouse.y);
        return false;
    } else if (e->p.type==D_CLIP_DATA) {
        /* Paste into the line being edited; stop at the first line break so a paste never runs a command. */
        const char *text;
        size_t n,len=strlen(edit);
        if (!clipboard_text(e,&text,&n)) return false;
        size_t take=0;
        while (take<n && text[take]!='\n' && text[take]!='\r' && len+take+1<sizeof(edit)) take++;
        memmove(edit+caret+take,edit+caret,len-caret+1);
        memcpy(edit+caret,text,take);
        caret+=take;
    }
    else if (e->p.type==D_KEY) return input(e);
    else if (e->p.type==D_MOUSE && e->p.mouse.wheel) offset+=3*e->p.mouse.wheel;
    else if (e->p.type!=D_RESIZE && e->p.type!=D_FOCUS && e->p.type!=D_BLUR) return false;
    return true;
}
/* One process serves both the window and the shell's pipe: poll wakes it for either. */
int main(void) {
    if (!window_create(&win,"Terminal",590,315,ICON_TERMINAL)) return 1;
    window_action(&win,"clear","Ekranı temizle");
    if (!start_shell()) failure="Kabuk başlatılamadı";
    draw();
    GuiEvent e;
    for (bool open=true; open;) {
        struct prizma_pollfd fds[2]={{PRIZMA_POLL_MAILBOX,PRIZMA_POLL_IN,0},{shell_out,PRIZMA_POLL_IN,0}};
        if (poll(fds,shell_out>=0?2:1,-1)<0) break;
        bool redraw=false;
        if (shell_out>=0 && fds[1].revents) {
            char data[1024];
            int64_t n=read(shell_out,data,sizeof(data));
            if (n<=0) break;
            backlog=0;
            for (int64_t i=0;i<n;i++) feed(data[i]);
            redraw=true;
        }
        int rc;
        while ((rc=window_next(&win,&e,0))>0) {
            if (e.p.type==D_CLOSE) { open=false; break; }
            if (!e.p.type) continue; /* not from the desktop */
            redraw|=handle(&e);
        }
        if (rc<0) break;
        if (redraw && open) draw();
    }
    stop_child(shell_pid);
    window_destroy(&win);
    return 0;
}
