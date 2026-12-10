/* the co-op connection (net.c) */
enum { NET_OFF, NET_HOSTING, NET_JOINING, NET_CONNECTED, NET_FAILED, NET_LOST };
void net_set_logger(void (*logger)(const char *, ...));
int net_host(int port, int upnp);              /* starts listening (background thread) */
int net_join(const char *addr, int port);      /* starts connecting; addr may be "ip:port" */
void net_stop(void);
int net_state(void);
void net_status(char *out, int n);             /* a line for the player */
void net_address(char *out, int n);            /* host: the address to give player 2 */
int net_send(int type, const void *data, int len);
int net_recv(int *type, void *buf, int cap);   /* -1: nothing waiting */
