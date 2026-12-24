#include "csapp.h"

/* Recommended max cache and object sizes */
#define MAX_CACHE_SIZE 1049000
#define MAX_OBJECT_SIZE 102400
#define MAX_ENTRIES_SIZE 512

/* You won't lose style points for including this long line in your code */
static const char *user_agent_hdr = "User-Agent: Mozilla/5.0 (X11; Linux x86_64; rv:10.0.3) Gecko/20120305 Firefox/10.0.3\r\n";

/* Linux 时钟接口 */
static uint64_t now_ns()
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000LL + (uint64_t)ts.tv_nsec;
}

/* 缓存(读者-写者) */
typedef struct {
  char *key; // uri
  char *buf; // 缓存服务器响应
  uint64_t last_used;
  size_t sz;
} Entry;

typedef struct {
  Entry entries[MAX_ENTRIES_SIZE];
  size_t cache_size;
  sem_t w;     // 控制对访问共享对象的临界区的访问
  sem_t mutex; // 保护对共享变量 readcnt 的访问
  int readcnt; // 统计当前在临界区中的读者数量
} Cache;

Cache cache;

void cache_init()
{
  cache.cache_size = 0;
  Sem_init(&cache.w, 0, 1);
  Sem_init(&cache.mutex, 0, 1);
  cache.readcnt = 0;
}

// 移除最近最少使用(LRU)的 entry，必须持有 w 锁
static void cache_pop()
{
  Entry *e;
  int idx = -1;  // 最近最少使用的 entry 的下标
  uint64_t tick;
  for (int i = 0; i < MAX_ENTRIES_SIZE; i++) {
    e = &cache.entries[i];
    if (e->key  && (idx == -1 || e->last_used < tick)) {
      idx = i;
      tick = e->last_used;
    }
  }

  if (idx == -1) {
    fprintf(stderr, "cache_pop: cache is empty\n");
    return;
  }

  e = &cache.entries[idx];
  if (e->key)
    Free(e->key);
  if (e->buf)
    Free(e->buf);
  e->key = e->buf = NULL;
  e->last_used = 0;
  cache.cache_size -= e->sz; // 持有 w 锁，可以更新 cache 的字段
  e->sz = 0;
}

void cache_push(Entry *entry)
{
  if (!entry || !entry->key || !entry->buf) {
    fprintf(stderr, "cache_push: invalid params\n");
    return;
  }
  if (entry->sz == 0 || entry->sz > MAX_OBJECT_SIZE) {
    fprintf(stderr, "cache_push: invalid entry size\n");
    return;
  }
  
  P(&cache.w);

  while (cache.cache_size + entry->sz > MAX_CACHE_SIZE)
    cache_pop();

  // 遍历 entries 数组找到第一个空闲的槽，并插入
  // 如果槽已经满了，按 LRU 驱逐，重新找
  int i;
  for (i = 0; i <= MAX_ENTRIES_SIZE; i++) {
    if (i == MAX_ENTRIES_SIZE) {
      cache_pop();
      i = -1;
    } else if (cache.entries[i].key == NULL) {
      break;
    }
  }
  
  // 持有 w 锁，可以直接更改 cache 的字段(此时没有任何读者)
  cache.cache_size += entry->sz;

  cache.entries[i].key = Malloc(strlen(entry->key)+1);
  cache.entries[i].buf = Malloc(entry->sz);
  memcpy(cache.entries[i].key, entry->key, strlen(entry->key)+1);
  memcpy(cache.entries[i].buf, entry->buf, entry->sz);
  cache.entries[i].sz = entry->sz;

  cache.entries[i].last_used = now_ns();

  V(&cache.w);
}

// 成功返回 0，否则返回 -1
// cache_find 内部动态分配内存
int cache_find(char *key, char **bufp, size_t* sz)
{
  if (!key || !bufp || !sz) {
    fprintf(stderr, "cache_find: invalid params\n");
    return -1;
  }

  P(&cache.mutex);
  if (++cache.readcnt == 1)
    P(&cache.w);
  V(&cache.mutex);
  
  // 线性查找；将内容拷贝，而不是拷贝指针(读取数据需要有锁)
  int i;
  for (i = 0; i < MAX_ENTRIES_SIZE; i++) {
    if (cache.entries[i].key && strcmp(cache.entries[i].key, key) == 0) {
      *sz = cache.entries[i].sz;
      *bufp = Malloc(*sz);
      memcpy(*bufp, cache.entries[i].buf, *sz);

      P(&cache.mutex);
      cache.entries[i].last_used = now_ns();
      V(&cache.mutex);
      break;
    }
  }

  P(&cache.mutex);
  if (--cache.readcnt == 0)
    V(&cache.w);
  V(&cache.mutex);

  if (i == MAX_ENTRIES_SIZE)
    return -1;

  return 0;
}


/* 函数签名 */
void *handler(void *);
void doit(int);
int parse_uri(char *, char *, char *, char *);
void forward_requesthdrs(rio_t*, int, char *);
void forward_response(int, int, char *);


int main(int argc, char **argv)
{
	int listenfd, *connfdp;
	socklen_t clientlen;
	struct sockaddr_storage clientaddr;
  pthread_t tid;

	/* Check command line args */
	if (argc != 2) {
		fprintf(stderr, "usage: %s <port>\n", argv[0]);
		exit(1);
	}

  listenfd = Open_listenfd(argv[1]);
  cache_init();

  Signal(SIGPIPE, SIG_IGN);
  while (1) {
    clientlen = sizeof(struct sockaddr_storage);
    connfdp = Malloc(sizeof(int));
    *connfdp  = Accept(listenfd, (SA*)&clientaddr, &clientlen);
    Pthread_create(&tid, NULL, &handler, connfdp);
  }
}

/* 处理客户端请求的线程 */
void *handler(void *vargp)
{
  Pthread_detach(pthread_self());
  int connfd = *(int*)vargp;
  Free(vargp);
  doit(connfd);

  return NULL;
}

void doit(int connfd)
{
  rio_t rio;
  int servfd;
	char buf[MAXLINE], method[MAXLINE], uri[MAXLINE], version[MAXLINE];
  char hostname[MAXLINE], port[MAXLINE], path[MAXLINE];

  Rio_readinitb(&rio, connfd);

  // 读取请求行
  if (!Rio_readlineb(&rio, buf, MAXLINE)) {
    Close(connfd);
    return;
  }
  sscanf(buf, "%s %s %s", method, uri, version);

  // 解析 uri 并向服务器发送连接请求
  if (parse_uri(uri, hostname, port, path) < 0) {
    Close(connfd);
    return;
  }

  // 缓存命中
  char *response;
  size_t sz;
  if (cache_find(uri, &response, &sz) == 0) {
    Rio_writen(connfd, response, sz);
    if (response)
      Free(response);
    Close(connfd);
    return;
  }

  // 缓存未命中
  servfd = Open_clientfd(hostname, port);

  // 发送请求行到服务器
  snprintf(buf, MAXLINE, "%s %s %s\r\n", method, path, version);
  Rio_writen(servfd, buf, strlen(buf));
  
  // 读取头部字段内容，并发送到服务器 servfd
  forward_requesthdrs(&rio, servfd, hostname);
  
  // 转发服务器响应到客户端
  forward_response(connfd, servfd, uri);

  Close(connfd);
  Close(servfd);
}

// 解析 uri (比如，http://www.njtech.edu.cn/hub/index.html)
// 成功返回 0，否则返回 -1
int parse_uri(char *uri, char *hostname, char *port, char *path)
{
  char *ptr;
  
  int sz = strlen(uri)+1;
  char uri_bak[sz];
  memcpy(uri_bak, uri, sz);

  if (strncmp(uri_bak, "http://", 7))
    return -1;

  // 路径名
  *path = '/';
  if ((ptr = strchr(uri_bak+7, '/'))) {
    strncpy(path+1, ptr+1, MAXLINE-1);
    *ptr = '\0';
  }

  // 端口号
  if ((ptr = strchr(uri_bak+7, ':'))) {
    strncpy(port, ptr+1, MAXLINE);
    *ptr = '\0';
  } else {
    port[0] = '8'; port[1] = '0'; 
    port[2] = '\0';
  }

  // 域名
  strncpy(hostname, uri_bak+7, MAXLINE);
  
  return 0;
}

/* 从客户端读请求头，并转发给服务端 */
void forward_requesthdrs(rio_t *client_rp, int servfd, char *hostname)
{
  char buf[MAXLINE];

  for (;;) {
    if(!Rio_readlineb(client_rp, buf, MAXLINE))
      break;
    if (!strcmp(buf, "\r\n"))
      break;
    Rio_writen(servfd, buf, strlen(buf));
  }

  // Host header
  sprintf(buf, "Host: %s\r\n", hostname);
  Rio_writen(servfd, buf, strlen(buf));

  // User-Agent header
  sprintf(buf, "%s", user_agent_hdr);
  Rio_writen(servfd, buf, strlen(buf));

  // Close
  sprintf(buf, "Connection: close\r\n");
  Rio_writen(servfd, buf, strlen(buf));
  sprintf(buf, "Proxy-Connection: close\r\n");
  Rio_writen(servfd, buf, strlen(buf));

  Rio_writen(servfd, "\r\n", 2);
}

/* 转发服务端的响应到客户端 */
void forward_response(int connfd, int servfd, char *key)
{
  char buf[MAXLINE], *response, *ptr; 
  rio_t serv_rio;
  int n, sz = 0; 

  response = Malloc(MAX_OBJECT_SIZE);
  ptr = response;
  Rio_readinitb(&serv_rio, servfd);
  while ((n = Rio_readnb(&serv_rio ,buf, MAXLINE)) != 0) {
    Rio_writen(connfd, buf, n);
    if (sz + n <= MAX_OBJECT_SIZE)
      memcpy(ptr, buf, n);
    sz += n;
    ptr += n;
  }

  // 将服务器响应写入缓存
  Entry entry;
  entry.key = Malloc(strlen(key)+1);
  entry.buf = Malloc(sz);
  memcpy(entry.key, key, strlen(key)+1);
  memcpy(entry.buf, response, sz);
  entry.sz = sz;
  cache_push(&entry);
  
  Free(entry.key);
  Free(entry.buf);
  Free(response);
}