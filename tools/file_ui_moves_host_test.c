// 文件页真实移动/改名入口与设置写入契约；所有路径映射到临时目录。
// Production file-page move/rename entry points and setting writes; all paths map into a temporary directory.
static unsigned case_number;
static char case_root[288], source_path[288], destination[288], original_background[288];

static void make_directory(const char *path) {
    char physical[1024]; mapped_path(path, physical);
    for (char *p=physical+1; *p; ++p) {
        if (*p!='/') continue;
        *p=0; assert(!mkdir(physical,0700)||errno==EEXIST); *p='/';
    }
    assert(!mkdir(physical,0700)||errno==EEXIST);
}
static void make_file(const char *path) {
    char parent[288],physical[1024]; strcpy(parent,path);
    *strrchr(parent,'/')=0; make_directory(parent); mapped_path(path,physical);
    FILE *file=fopen(physical,"wb");assert(file);
    assert(fwrite("image",1,5,file)==5&&!fclose(file));
}
static bool exists(const char *path) { struct stat st;return stat(path,&st)==0; }
static void begin_case(bool directory) {
    snprintf(case_root,sizeof(case_root),"/sdcard/pictures/case-%u",++case_number);
    snprintf(source_path,sizeof(source_path),"%s/%s",case_root,directory?"album":"bg.png");
    strcpy(s_selected.path,source_path);
    strcpy(s_selected.name,directory?"album":"bg.png");s_selected.is_dir=directory;
    if(directory) {
        make_directory(source_path);
        snprintf(original_background,sizeof(original_background),"%s/nested/bg.png",source_path);
        char book[288];snprintf(book,sizeof(book),"%s/book.epub",source_path);make_file(book);
    } else strcpy(original_background,source_path);
    make_file(original_background);strcpy(s_book_background,original_background);
    s_system_font[0]=s_font[0]=s_wallpaper[0]=0;
    s_message[0]=s_editor_notice[0]=s_editor_ext[0]=0;
    strcpy(s_editor,directory?"renamed":"renamed.png");
    s_view=FILE_VIEW_MOVE;
    rename_fails=nvs_fails=false;metadata_ok=true;
    rename_calls=nvs_calls=book_moves=book_clears=notifications=leaves=keyboard_ends=0;
}
static void set_destination(bool rename_item,const char *root) {
    if(rename_item) snprintf(destination,sizeof(destination),"%s/%s",case_root,s_editor);
    else {
        snprintf(s_dir,sizeof(s_dir),"%s/dest-%u",root,case_number);
        make_directory(s_dir);
        snprintf(destination,sizeof(destination),"%s/%s",s_dir,s_selected.name);
    }
}
static void execute(bool rename_item) {
    if(rename_item){s_view=FILE_VIEW_RENAME;assert(save_rename()==APP_REDRAW_PAGE);}
    else assert(move_selected()==APP_REDRAW_PAGE);
}
static void assert_completed(bool rename_item,bool directory,const char *background,bool saved) {
    assert(!exists(source_path)&&exists(destination));
    assert(rename_calls==1&&nvs_calls==1&&notifications==1);
    assert(!strcmp(s_book_background,background));
    assert(strstr(s_message,saved?(rename_item?"重命名完成":"移动完成"):"保存失败，请检查设置存储"));
    if(directory)assert(book_moves==1&&book_clears==1);
    if(rename_item)assert(s_view==FILE_VIEW_ACTIONS&&keyboard_ends==1&&!strcmp(s_selected.path,destination));
    else assert(leaves==1);
}
static void successful_moves(void) {
    // 根图片文件夹改名会把背景移出允许目录；同样恢复默认。
    // Renaming the pictures root moves the background out of its allowed directory and restores default.
    begin_case(true);strcpy(source_path,"/sdcard/pictures");
    strcpy(s_selected.path,source_path);strcpy(s_selected.name,"pictures");
    strcpy(case_root,"/sdcard");strcpy(s_editor,"pictures-renamed");set_destination(true,NULL);
    execute(true);assert_completed(true,true,"",true);
    assert(!rename(destination,source_path));

    for(int rename_item=0;rename_item<2;++rename_item)for(int directory=0;directory<2;++directory){
        begin_case(directory);set_destination(rename_item,"/sdcard/pictures");
        char expected[288];assert(rebased_path(original_background,source_path,destination,expected,sizeof(expected)));
        execute(rename_item);assert_completed(rename_item,directory,expected,true);
        assert(exists(expected));
    }
    // 移出图片目录时清空；pictures 的相似前缀也属于目录外。
    // Clear when leaving pictures, including destinations that only share its text prefix.
    const char *outside[]={"/sdcard/elsewhere","/sdcard/pictures-old"};
    for(unsigned i=0;i<sizeof(outside)/sizeof(outside[0]);++i)for(int directory=0;directory<2;++directory){
        begin_case(directory);set_destination(false,outside[i]);execute(false);
        assert_completed(false,directory,"",true);
    }

}
static void unchanged_prefixes(void) {
    for(int rename_item=0;rename_item<2;++rename_item)for(int directory=0;directory<2;++directory){
        begin_case(directory);
        snprintf(original_background,sizeof(original_background),"%s/%s",case_root,directory?"album-other/bg.png":"bg.png-other");
        make_file(original_background);strcpy(s_book_background,original_background);
        set_destination(rename_item,"/sdcard/pictures");execute(rename_item);
        assert(!exists(source_path)&&exists(destination)&&!nvs_calls);
        assert(!strcmp(s_book_background,original_background));
        assert(strstr(s_message,rename_item?"重命名完成":"移动完成"));
    }
    begin_case(false);s_book_background[0]=0;set_destination(false,"/sdcard/pictures");execute(false);
    assert(!nvs_calls&&!s_book_background[0]&&exists(destination));
}
static void failed_moves(void) {
    for(int rename_item=0;rename_item<2;++rename_item)for(int directory=0;directory<2;++directory){
        begin_case(directory);set_destination(rename_item,"/sdcard/elsewhere");rename_fails=true;
        execute(rename_item);
        assert(exists(source_path)&&!exists(destination)&&rename_calls==1&&!nvs_calls&&!notifications);
        assert(!strcmp(s_book_background,original_background)&&!strcmp(s_selected.path,source_path));
        assert(strstr(rename_item?s_editor_notice:s_message,rename_item?"重命名失败":"移动失败"));
    }
    // 目标冲突同样不能更改设置。
    // Destination collisions must also preserve the setting.
    for(int rename_item=0;rename_item<2;++rename_item){
        begin_case(false);set_destination(rename_item,"/sdcard/pictures");make_file(destination);
        execute(rename_item);
        assert(exists(source_path)&&!rename_calls&&!nvs_calls&&!notifications);
        assert(!strcmp(s_book_background,original_background));
    }
}
static void failed_settings(void) {
    const char *roots[]={"/sdcard/pictures","/sdcard/outside"};
    for(int rename_item=0;rename_item<2;++rename_item)for(int directory=0;directory<2;++directory)
        for(int outside=0;outside<(rename_item?1:2);++outside){
            begin_case(directory);set_destination(rename_item,roots[outside]);nvs_fails=true;
            execute(rename_item);assert_completed(rename_item,directory,original_background,false);
        }
    // 背景写入成功但书籍迁移失败时仍使用原部分成功文案。
    // A book-metadata failure still reports partial success after a successful background write.
    begin_case(true);set_destination(false,"/sdcard/pictures");metadata_ok=false;
    char expected[288];assert(rebased_path(original_background,source_path,destination,expected,sizeof(expected)));
    execute(false);assert(!strcmp(s_book_background,expected)&&strstr(s_message,"保存失败"));
    assert(exists(destination)&&notifications==1&&nvs_calls==1&&book_moves==1);
}
static void long_settings(void) {
    // 父目录改名/移动后，文件路径仍合法但背景后缀可能超过 NVS 的 288 字节容量。
    // A parent rename/move may fit the file path while its background descendant exceeds NVS's 288-byte capacity.
    for(int rename_item=0;rename_item<2;++rename_item)for(int target_length=287;target_length<=288;++target_length){
        begin_case(true);
        if(rename_item){strcpy(s_editor,"album-with-a-longer-name");set_destination(true,NULL);}
        else set_destination(false,"/sdcard/pictures/a-longer-parent-directory");
        size_t suffix_length=(size_t)target_length-strlen(destination);
        char suffix[256];assert(suffix_length>8&&suffix_length<sizeof(suffix));
        memset(suffix,'a',suffix_length);suffix[0]='/';memcpy(suffix+suffix_length-7,"/bg.png",8);
        assert(snprintf(original_background,sizeof(original_background),"%s%s",source_path,suffix)<288);
        make_file(original_background);strcpy(s_book_background,original_background);
        if(target_length==288){
            assert(!moved_settings_fit(source_path,destination));execute(rename_item);
            assert(exists(source_path)&&!exists(destination)&&!rename_calls&&!nvs_calls&&!notifications);
            assert(!strcmp(s_book_background,original_background));
            assert(strstr(rename_item?s_editor_notice:s_message,"设置路径过长"));
        } else {
            char expected[288];assert(rebased_path(original_background,source_path,destination,expected,sizeof(expected)));
            assert(strlen(expected)==287&&moved_settings_fit(source_path,destination));
            execute(rename_item);assert_completed(rename_item,true,expected,true);
        }
    }
    // 移到图片目录外时只清空设置，无须容纳已不再保存的长后缀。
    // Moving outside pictures clears the setting without storing the longer descendant path.
    begin_case(true);set_destination(false,"/sdcard/a-long-outside-parent-directory");
    char suffix[256];size_t length=288-strlen(destination);
    assert(length>8&&length<sizeof(suffix));
    memset(suffix,'a',length);suffix[0]='/';memcpy(suffix+length-7,"/bg.png",8);
    assert(snprintf(original_background,sizeof(original_background),"%s%s",source_path,suffix)<288);
    make_file(original_background);strcpy(s_book_background,original_background);
    assert(moved_settings_fit(source_path,destination));execute(false);
    assert(!exists(source_path)&&exists(destination)&&rename_calls==1&&nvs_calls==1&&notifications==1);
    assert(!s_book_background[0]&&leaves==1);
    // 原有字体和壁纸预检限制仍有效。
    // Existing font and wallpaper preflight limits remain effective.
    char updated[288];
    const char *old="/sdcard/pictures/a",*next="/sdcard/pictures/longer";
    char *paths[]={s_system_font,s_font,s_wallpaper};const int limits[]={160,160,288};
    for(int i=0;i<3;++i){
        begin_case(false);size_t length=(size_t)limits[i]-1-(strlen(next)-strlen(old));
        strcpy(paths[i],old);paths[i][strlen(old)]='/';
        memset(paths[i]+strlen(old)+1,'a',length-strlen(old)-1);paths[i][length]=0;
        assert(rebased_path(paths[i],old,next,updated,sizeof(updated))&&strlen(updated)==(size_t)limits[i]-1);
        assert(moved_settings_fit(old,next));paths[i][length]='a';paths[i][length+1]=0;
        assert(!moved_settings_fit(old,next));
    }
}
int main(int argc,char **argv) {
    assert(argc==2);physical_root=argv[1];
    successful_moves();unchanged_prefixes();failed_moves();failed_settings();long_settings();
    printf("PASS: %u production move/rename cases: file/parent rebase, outside reset, prefix boundaries, 287/288-byte preflight, failed file moves and NVS partial success\n",case_number);
    return 0;
}
