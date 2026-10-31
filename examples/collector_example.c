/* Replace this synthetic collector with your module's incoming events.
   Build from the project root using the command in docs/수집모듈연동.md. */
#include <stdio.h>
#include <string.h>
#include "keyper.h"

int main(void) {
    KpOptions options={L"build/collector-example.db",KP_AI_DEMO,NULL,NULL};
    KpInputEvent event={0}; KpSnapshot snapshot; char error[KP_TEXT];
    KpApp *app=kp_app_create(&options,error,sizeof(error));
    unsigned i;
    if(!app) { fprintf(stderr,"%s\n",error);return 1; }
    if(!kp_app_connect(app,"collector:keyboard-1","example:stable-device-path","Example keyboard")) {
        kp_app_destroy(app);return 2;
    }
    kp_app_set_input_ready(app,1);
    if(!kp_app_wait_idle(app,5000)) {kp_app_destroy(app);return 3;}
    event.schema_version=1;event.session_id=1;
    strcpy(event.device_id,"collector:keyboard-1");
    for(i=0;i<64;++i) {
        event.sequence_no=i+1;event.timestamp_us=1000000+(uint64_t)i*2000;
        event.key_code=30;event.key_action=(uint8_t)(i%2==0);
        if(!kp_app_submit(app,&event)) fprintf(stderr,"Input rejected or queue full\n");
    }
    if(!kp_app_wait_idle(app,5000)) {kp_app_destroy(app);return 3;}
    kp_app_snapshot(app,&snapshot);
    printf("DEMO only: completed windows=%llu, suspicious episodes=%llu\n",
        (unsigned long long)snapshot.completed_windows,(unsigned long long)snapshot.suspicious_events);
    kp_app_disconnect(app,"collector:keyboard-1");
    kp_app_destroy(app);
    return 0;
}
