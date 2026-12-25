/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * The shape XNU's grammars have: a three-argument realloc over the grammar's own
 * allocator (OSUnserialize.y:134), with the two-argument call written as
 * (realloc)(addr, nsize) so the macro cannot reach it (OSUnserializeXML.y:195).
 * byacc's skeleton grows the parser stack with `realloc(p, n)`; under this
 * prelude that used to be a macro call with the wrong number of arguments.
 * The input nests NEST deep, which forces the skeleton to grow its stack.
 */
%{
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *realloc3(void *addr, size_t osize, size_t nsize);

#define realloc(addr, osize, nsize) realloc3(addr, osize, nsize)

static void *realloc3(void *addr, size_t osize, size_t nsize)
{
	(void)osize;
	return (realloc)(addr, nsize);
}

#ifdef SIZED
/*
 * The second shape (patch 02): an allocator that must be told the size of the
 * block it grows, as XNU's kernel allocator must. The skeleton hands the old
 * size to YYSTACK_REALLOC; this one checks every size it is told against the
 * size it gave out, and never reaches the C library's realloc.
 */
static void *stack_realloc(void *addr, size_t osize, size_t nsize);

#define YYSTACK_REALLOC(addr, osize, nsize) stack_realloc(addr, osize, nsize)
#endif

#define NEST 1200

int yylex(void);
void yyerror(const char *s);
%}

%token NUMBER

%%
input:
	/* empty */
	| input '(' input ')'
	| NUMBER
		{
			/* The grammar's own code keeps the three-argument form. */
			int *cell = realloc(NULL, 0, sizeof(*cell));
			free(cell);
		}
	;
%%

static int open_depth;
static int max_depth;
static int sent;

int yylex(void)
{
	if (sent < NEST) {
		sent++;
		open_depth++;
		if (open_depth > max_depth)
			max_depth = open_depth;
		return '(';
	}
	if (sent < 2 * NEST) {
		sent++;
		open_depth--;
		return ')';
	}
	return 0;
}

#ifdef SIZED
static struct {
	void *addr;
	size_t size;
} tracked_stack[2];
static int grown;

static void *stack_realloc(void *addr, size_t osize, size_t nsize)
{
	void *nmem;
	int slot = tracked_stack[0].addr == addr ? 0 : 1;

	if (tracked_stack[slot].addr != addr || tracked_stack[slot].size != osize) {
		fprintf(stderr, "byacc-realloc: the skeleton said %zu bytes for a block of %zu\n",
		    osize, tracked_stack[slot].size);
		exit(1);
	}
	nmem = malloc(nsize);
	if (nmem == NULL)
		return NULL;
	if (addr != NULL) {
		memcpy(nmem, addr, osize);
		free(addr);
		grown++;
	}
	tracked_stack[slot].addr = nmem;
	tracked_stack[slot].size = nsize;
	return nmem;
}
#endif

void yyerror(const char *s)
{
	fprintf(stderr, "yyerror: %s\n", s);
}

int main(void)
{
	if (yyparse() != 0) {
		fprintf(stderr, "byacc-realloc: the grammar did not parse\n");
		return 1;
	}
	if (max_depth < NEST) {
		fprintf(stderr, "byacc-realloc: the stack never nested (%d)\n", max_depth);
		return 1;
	}
#ifdef SIZED
	if (grown < 2) {
		fprintf(stderr, "byacc-realloc: the sized allocator never grew a stack (%d)\n", grown);
		return 1;
	}
	printf("byacc-realloc: sized allocator grew the stacks %d times\n", grown);
#endif
	printf("byacc-realloc: nested %d deep\n", max_depth);
	return 0;
}
