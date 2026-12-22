#include "csapp.h"

/* Recommended max cache and object sizes */
#define MAX_CACHE_SIZE 1049000
#define MAX_OBJECT_SIZE 102400

/* You won't lose style points for including this long line in your code */
static const char *user_agent_hdr = "User-Agent: Mozilla/5.0 (X11; Linux x86_64; rv:10.0.3) Gecko/20120305 Firefox/10.0.3\r\n";

/* 函数签名 */
void *handler(void *);
void doit(int);
int parse_uri(char *, char *, char *, char *);
void forward_requesthdrs(rio_t*, int, char *);
void forward_response(int, int);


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
  if (!Rio_readlineb(&rio, buf, MAXLINE))
    return;
  sscanf(buf, "%s %s %s", method, uri, version);

  // 解析 uri 并向服务器发送连接请求
  if (parse_uri(uri, hostname, port, path) < 0)
    return;
  servfd = Open_clientfd(hostname, port);

  // 发送请求行到服务器
  snprintf(buf, MAXLINE, "%s %s %s\r\n", method, path, version);
  Rio_writen(servfd, buf, strlen(buf));
  
  // 读取头部字段内容，并发送到服务器 servfd
  forward_requesthdrs(&rio, servfd, hostname);
  
  // 转发服务器响应到客户端
  forward_response(connfd, servfd);

  Close(connfd);
  Close(servfd);
}

// 解析 uri (比如，http://www.njtech.edu.cn/hub/index.html)
// 成功返回 0，否则返回 -1
int parse_uri(char *uri, char *hostname, char *port, char *path)
{
  char *ptr;

  if (strncmp(uri, "http://", 7))
    return -1;

  // 路径名
  *path = '/';
  if ((ptr = strchr(uri+7, '/'))) {
    strncpy(path+1, ptr+1, MAXLINE-1);
    *ptr = '\0';
  }

  // 端口号
  if ((ptr = strchr(uri+7, ':'))) {
    strncpy(port, ptr+1, MAXLINE);
    *ptr = '\0';
  } else {
    port[0] = '8'; port[1] = '0'; 
    port[2] = '\0';
  }

  // 域名
  strncpy(hostname, uri+7, MAXLINE);
  
  return 0;
}

/* 从客户端读请求头，并转发给服务端 */
void forward_requesthdrs(rio_t *client_rp, int servfd, char *hostname)
{
  char buf[MAXLINE];

  for (;;) {
    Rio_readlineb(client_rp, buf, MAXLINE);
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
void forward_response(int connfd, int servfd)
{
  char buf[MAXLINE]; 
  rio_t serv_rio;

  Rio_readinitb(&serv_rio, servfd);
  int n;
  while ((n = Rio_readnb(&serv_rio ,buf, MAXLINE)) != 0)
    Rio_writen(connfd, buf, n);
}