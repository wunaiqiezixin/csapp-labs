#include "cachelab.h"
#include <stdint.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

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
void push(uint64_t addr)
{
  uint64_t tag;
  int s = cache.s, b = cache.b;
  parse_addr(addr, &tag, &s, &b);

  // 向后寻找第一个 valid=0 的节点插入
  CacheLine *line = cache.buckets[s]->next;
  for (;;) {
    // 没有空闲的行，进行驱逐
    if (line == cache.buckets[s])
      pop(s);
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


