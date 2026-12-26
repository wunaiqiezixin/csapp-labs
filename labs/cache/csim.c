#include "cachelab.h"
#include <stdint.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

const size_t MAXLINE = 1024;
const int m = 64;

static void err_die(const char *msg) {
  fprintf(stderr, "%s\n", msg);
  exit(1);
}

static int parse_addr(uint64_t addr, uint64_t *tag, int *s, int *b)
{
  int s_sz = *s, b_sz = *b;
  int t_sz = m - s_sz - b_sz;

  *tag = addr >> (s_sz + b_sz);
  *s = addr << t_sz >> (t_sz + b_sz);
  *b = addr << (t_sz + s_sz) >> (t_sz + s_sz);

  return 0;
}

/* 高速缓存存储器 (s E b) */

// 高速缓存一行的信息
typedef struct CacheLine{
  int valid;
  uint64_t tag;
  struct CacheLine *prev;
  struct CacheLine *next;
} CacheLine ;

// 高速缓存
typedef struct {
  int s, E, b;
  CacheLine *cacheLines; // 所有缓存行
  CacheLine **buckets;   // 按组分桶
} Cache ;

Cache cache;


// 初始化高速缓存存储器
void init(int s, int E, int b)
{
  cache.s = s;
  cache.E = E;
  cache.b = b;
  
  int S = 1u << s;

  // 分配所有高速缓存行
  cache.cacheLines = malloc(S * (E+1) * sizeof(CacheLine));
  if (!cache.cacheLines)
    err_die("malloc error");
  
  // 哨兵节点
  cache.buckets = malloc(S * sizeof(CacheLine*));
  if (cache.buckets == NULL)
    err_die("malloc error");
  for (int i = 0; i < S; i++)
    cache.buckets[i] = &cache.cacheLines[S * E + i];

  // 按组分桶
  for (int i = 0; i < S; i++) {
    CacheLine *cur = cache.buckets[i];
    cur->next = cur->prev = cur;
    for (int j = 0; j < E; j++) {
      CacheLine *node = &cache.cacheLines[i * E + j];
      node->valid = 0;
      node->tag = 0;
      node->prev = cur;
      node->next = cur->next;
      cur->next->prev = node;
      cur->next = node;
    }
  }
}

// 驱逐第 i 组的一行
static void pop(int i)
{
  // 向前遍历找到第一个 valid=1 的节点驱逐
  CacheLine *node = NULL;
  for (node = cache.buckets[i]->prev; node != cache.buckets[i]; node = node->prev) {
    if (node->valid)
      break;
  }

  if (node == cache.buckets[i])
    err_die("no valid lines");

  // 驱逐，将 valid 置为 0
  node->valid = 0; 

  // 将空闲的行放到链表前面
  node->prev->next = node->next;
  node->next->prev = node->prev;
  node->prev = cache.buckets[i];
  node->next = cache.buckets[i]->next;
  cache.buckets[i]->next->prev = node;
  cache.buckets[i]->next = node;
}

// 向高速缓存插入一行
// 返回驱逐的次数
int push(uint64_t addr)
{
  uint64_t tag;
  int s = cache.s, b = cache.b, rc = 0;
  parse_addr(addr, &tag, &s, &b);

  // 向后寻找第一个 valid=0 的节点插入
  CacheLine *line = cache.buckets[s]->next;
  for (;;) {
    // 没有空闲的行，进行驱逐
    if (line == cache.buckets[s]) {
      pop(s);
      rc++;
    }
    // 成功找到空闲的行
    else if (line->valid == 0) {
      line->valid = 1;
      line->tag = tag;
      if (line != cache.buckets[s]->next) {
        line->prev->next = line->next;
        line->next->prev = line->prev;
        line->prev = cache.buckets[s];
        line->next = cache.buckets[s]->next;
        cache.buckets[s]->next->prev = line;
        cache.buckets[s]->next = line;
      }
      break;
    }
    
    line = line->next;
  }

  return rc;
}

// 访问，成功返回 0，否则返回 -1
int lookup(uint64_t addr)
{
  uint64_t tag;
  int s = cache.s, b = cache.b;
  parse_addr(addr, &tag, &s, &b);

  CacheLine *line;
  for (line = cache.buckets[s]->next; line != cache.buckets[s]; line = line->next) {
    if (line->valid && line->tag == tag) {
      if (line != cache.buckets[s]->next) {
        line->prev->next = line->next;
        line->next->prev = line->prev;
        line->prev = cache.buckets[s];
        line->next = cache.buckets[s]->next;
        cache.buckets[s]->next->prev = line;
        cache.buckets[s]->next = line;
      }
      return 0;
    }
  }

  return -1;
}

int hits = 0, misses = 0, evictions = 0;

// 辅助函数
static void Access(uint64_t addr, const int verbose)
{
  int rc = 0;
  if (lookup(addr) == 0) {
    hits++;
    if (verbose)
      printf(" hit");
  } else {
    misses++;
    if (verbose)
      printf(" miss");
    rc = push(addr);
  }
  evictions += rc;
  while (verbose && rc--)
    printf(" eviction");
}


int main(int argc, char **argv)
{
  int s = -1, E = -1, b = -1;
  int verbose = 0;
  const char *t = NULL;

  int opt;
  while ((opt = getopt(argc, argv, ":s:E:b:t:vh")) != -1) {
    switch (opt) {
    case 's':
      s = atoi(optarg);
      break;
    case 'E':
      E = atoi(optarg);
      break;
    case 'b':
      b = atoi(optarg);
      break;
    case 't':
      t = optarg;
      break;
    case 'v':
      verbose = 1;
      break;
    case 'h':
      exit(0);
    case '?':
      exit(1);
    case ':':
      exit(1);
    }
  }

  if (s == -1 || E == -1 || b == -1 || t == NULL)
    err_die("Missing required command line argument");

  init(s, E, b);

  char op;
  unsigned long long addr;
  int sz;

  FILE *file = fopen(t, "r");
  if (file == NULL)
    err_die("fopen failed");

  char buf[MAXLINE];
  while (fgets(buf, MAXLINE, file)) {
    if (sscanf(buf, " %c %llx,%d", &op, &addr, &sz) != 3 || op == 'I')
      continue;
    if (verbose)
      printf("%c %llx,%d", op, addr, sz);

    if (op == 'L' || op == 'S') {
      Access((uint64_t)addr, verbose);
    } else if (op == 'M') {
      Access((uint64_t)addr, verbose);
      Access((uint64_t)addr, verbose);
    }

    if (verbose)
      printf("\n");
  }

  printSummary(hits, misses, evictions);

  fclose(file);
  return 0;
}