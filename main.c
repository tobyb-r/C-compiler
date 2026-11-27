#include <stdio.h>

extern FILE *yyin;
extern int yyparse();

int main(int argc, char **argv) {
  yyin = fopen(argv[1], "r");

  return yyparse();
}
