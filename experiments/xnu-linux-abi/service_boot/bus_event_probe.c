/* Original libsystemd owns authentication, zero-interest event registration,
 * prepare-time mask changes and a real peer-to-peer D-Bus request/reply. */
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"BUS_EVENT_CHECK line=%d %s\n",__LINE__,#x);return 1;}}while(0)
struct state {sd_event *event;unsigned calls,replies;};
static int dispatch(sd_bus_message *message,void *userdata,sd_bus_error *error)
{
 (void)error;struct state *state=userdata;
 if(!sd_bus_message_is_method_call(message,"org.rdxnu.Test","Ping"))return 0;
 state->calls++;return sd_bus_reply_method_return(message,"s","native-service-event");
}
static int reply(sd_bus_message *message,void *userdata,sd_bus_error *error)
{
 (void)error;struct state *state=userdata;const char *text=NULL;
 if(sd_bus_message_is_method_error(message,NULL)||sd_bus_message_read(message,"s",&text)<0||strcmp(text,"native-service-event"))return sd_event_exit(state->event,1);
 state->replies++;return sd_event_exit(state->event,0);
}
static int expired(sd_event_source *source,uint64_t usec,void *userdata)
{(void)source;(void)usec;return sd_event_exit(((struct state *)userdata)->event,124);}
int main(void)
{
 setvbuf(stdout,NULL,_IONBF,0);struct state state={0};int pair[2];sd_bus *server=NULL,*client=NULL;sd_event_source *timer=NULL;
 CHECK(socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0,pair)==0&&sd_event_new(&state.event)>=0);
 CHECK(sd_bus_new(&server)>=0&&sd_bus_new(&client)>=0);
 CHECK(sd_bus_set_fd(server,pair[0],pair[0])>=0&&sd_bus_set_fd(client,pair[1],pair[1])>=0);
 CHECK(sd_bus_set_server(server,1,SD_ID128_MAKE(01,23,45,67,89,ab,cd,ef,01,23,45,67,89,ab,cd,ef))>=0);
 CHECK(sd_bus_add_filter(server,NULL,dispatch,&state)>=0&&sd_bus_start(server)>=0&&sd_bus_start(client)>=0);
 int result=sd_bus_attach_event(server,state.event,0);if(result<0)fprintf(stderr,"SERVER_ATTACH=%d\n",result);CHECK(result>=0);
 result=sd_bus_attach_event(client,state.event,0);if(result<0)fprintf(stderr,"CLIENT_ATTACH=%d\n",result);CHECK(result>=0);
 CHECK(sd_bus_call_method_async(client,NULL,NULL,"/org/rdxnu/Test","org.rdxnu.Test","Ping",reply,&state,"")>=0);
 struct timespec now;CHECK(clock_gettime(CLOCK_MONOTONIC,&now)==0);
 CHECK(sd_event_add_time(state.event,&timer,CLOCK_MONOTONIC,(uint64_t)now.tv_sec*1000000+(uint64_t)now.tv_nsec/1000+3000000,0,expired,&state)>=0);
 CHECK(sd_event_loop(state.event)==0&&state.calls==1&&state.replies==1);
 sd_event_source_unref(timer);sd_bus_flush_close_unref(client);sd_bus_flush_close_unref(server);sd_event_unref(state.event);
 puts("LINUX_ORIGINAL_LIBSYSTEMD_PEER_BUS_EVENT_REPLY_PASS");return 0;
}
