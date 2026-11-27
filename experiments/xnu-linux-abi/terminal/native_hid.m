/* VM platform keyboards may be user-space HID event services, not IOHIDDevice.
 * Narrow dynamic adapter to Apple's HID framework API, sourced from:
 * apple-oss-distributions/IOHIDFamily/HID/Headers/HIDEventSystemClient.h
 * apple-oss-distributions/IOHIDFamily/HID/Headers/HIDEventAccessors.h
 * This monitor receives events; it does not inject events or run WindowServer. */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <stdio.h>
@interface RDXNUHIDEvent : NSObject
@property(readonly) unsigned type;
@property(readonly) uint16_t keyboardUsagePage;
@property(readonly) uint16_t keyboardUsage;
@property(readonly) uint32_t keyboardDown;
@end
@interface RDXNUHIDClient : NSObject
- (instancetype)initWithType:(NSInteger)type;
- (void)setMatching:(NSDictionary *)matching;
- (void)setDispatchQueue:(dispatch_queue_t)queue;
- (void)setEventHandler:(void (^)(id,RDXNUHIDEvent *))handler;
- (void)activate;
- (void)cancel;
@property(readonly) NSArray *services;
@end
static RDXNUHIDClient *client;
static CFTypeRef event_server;
static dispatch_queue_t event_queue;
int rd_hid_event_start(void (*deliver)(unsigned,int))
{
 @autoreleasepool {
  if(!dlopen("/System/Library/PrivateFrameworks/HID.framework/HID",RTLD_NOW|RTLD_LOCAL))return -1;
  Class cls=NSClassFromString(@"HIDEventSystemClient");if(!cls)return -1;
  CFTypeRef (*create)(CFAllocatorRef)=dlsym(RTLD_DEFAULT,"IOHIDEventSystemCreate");
  bool (*open_server)(CFTypeRef,bool (*)(void *,void *,void *,CFTypeRef),void *,void *,uint32_t)=dlsym(RTLD_DEFAULT,"IOHIDEventSystemOpen");
  if(create&&open_server){event_server=create(kCFAllocatorDefault);
   bool opened=event_server&&open_server(event_server,NULL,NULL,NULL,0);
   printf("TTY_HID_EVENT_SERVER opened=%d\n",opened);
   if(opened){
    CFArrayRef (*services)(CFTypeRef,CFDictionaryRef)=dlsym(RTLD_DEFAULT,"IOHIDEventSystemCopyServices");
    CFArrayRef found=services?services(event_server,NULL):NULL;
    printf("TTY_HID_SERVER_SERVICES=%ld\n",found?CFArrayGetCount(found):-1L);
    if(found)CFRelease(found);
   }
   if(!opened&&event_server){CFRelease(event_server);event_server=NULL;}
  }
  client=[(RDXNUHIDClient *)[cls alloc] initWithType:1]; /* monitor, never admin */
  if(!client){fputs("TTY_HID_EVENT_MONITOR_DENIED\n",stderr);return -1;}
  [client setMatching:@{@"PrimaryUsagePage":@1,@"PrimaryUsage":@6}];
  event_queue=dispatch_queue_create("org.rdxnu.tty.hid",DISPATCH_QUEUE_SERIAL);
  [client setDispatchQueue:event_queue];
  [client setEventHandler:^(id service,RDXNUHIDEvent *event){
   (void)service;static bool seen;if(!seen){puts("TTY_HID_FIRST_EVENT");seen=true;}if(event.type==3&&event.keyboardUsagePage==7)deliver(event.keyboardUsage,event.keyboardDown!=0);
  }];
  [client activate];printf("TTY_HID_EVENT_MONITOR services=%lu\n",(unsigned long)client.services.count);return 0;
 }
}
void rd_hid_event_stop(void)
{
 if(client){[client cancel];[client release];client=nil;}
 if(event_queue){dispatch_sync(event_queue,^{});dispatch_release(event_queue);event_queue=NULL;}
 if(event_server){void (*close_server)(CFTypeRef,uint32_t)=dlsym(RTLD_DEFAULT,"IOHIDEventSystemClose");if(close_server)close_server(event_server,0);CFRelease(event_server);event_server=NULL;}
}
