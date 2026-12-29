#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    (void)argv;
    const char *path=getenv("ZEPHYRA_LAUNCH_REPORT");
    if(!path) return 2;
    FILE *file=fopen(path,"w");
    if(!file) return 3;
    fprintf(file,"%d\n",argc); fclose(file);
    return 0;
}
