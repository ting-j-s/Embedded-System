#define LOG_TAG "http"
#include <string.h>
#include <stdbool.h>
#include <finsh.h>
#include <webclient.h>
#include "pb_http.h"
#include "pb_log.h"

#define HTTP_HEADER_BYTES 2048
#define HTTP_MAX_RESPONSE_BYTES 16384
#define HTTP_USER_AGENT "PaiBot/ch09"
static bool url_supported(const char *url)
{
    if (!url) return false;
    if (!strncmp(url,"https://",8)) return url[8] != 0;
    return !strncmp(url,"http://",7) && url[7];
}
static bool identity_header_valid(const char *value)
{
    if (!value || !value[0]) return false;
    for (const char *p=value;*p;p++)
        if (*p=='\r' || *p=='\n') return false;
    return true;
}
static int take_response(struct webclient_session *session,char **response,size_t *length)
{
    size_t used=0;
    size_t cap=HTTP_MAX_RESPONSE_BYTES;
    if (session->content_length > 0 && (size_t)session->content_length < cap)
        cap=(size_t)session->content_length;
    char *buffer=rt_malloc(cap+1);
    if (!buffer && cap > 2048)
    {
        cap=2048;
        buffer=rt_malloc(cap+1);
    }
    if (!buffer) return -RT_ENOMEM;
    int result;
    while (used < cap && (result=webclient_read(session,buffer+used,cap-used))>0)
    {
        used+=(size_t)result;
    }
    if (used == cap && cap == HTTP_MAX_RESPONSE_BYTES)
    {
        char extra;
        result=webclient_read(session,&extra,1);
        if (result>0) { PB_LOGE("response exceeds %u bytes",HTTP_MAX_RESPONSE_BYTES); result=-RT_EFULL; }
    }
    else if (used == cap)
    {
        result=0;
    }
    if (result<0) { rt_free(buffer); return result; }
    buffer[used]=0;
    if (response) *response=buffer; else rt_free(buffer);
    if (length) *length=used;
    return 0;
}
static int request(const char *url,const char *json,const char *device_id,
                   const char *client_id,char **response,size_t *length)
{
    if (response) *response=RT_NULL;
    if (length) *length=0;
    if (!url_supported(url)) return -RT_EINVAL;
    if (device_id && (!identity_header_valid(device_id) || !identity_header_valid(client_id)))
        return -RT_EINVAL;
    struct webclient_session *session=webclient_session_create(HTTP_HEADER_BYTES);
    if (!session) return -RT_ENOMEM;
    webclient_set_timeout(session,6000);
    webclient_header_fields_add(session,"User-Agent: %s\r\n",HTTP_USER_AGENT);
    if (device_id)
        webclient_header_fields_add(session,
            "Device-Id: %s\r\nClient-Id: %s\r\nActivation-Version: 1\r\n",
            device_id,client_id);
    int status;
    if (json)
    {
        webclient_header_fields_add(session,"Content-Type: application/json\r\n");
        webclient_header_fields_add(session,"Content-Length: %u\r\n",(unsigned)strlen(json));
        status=webclient_post(session,url,json,strlen(json));
    }
    else status=webclient_get(session,url);
    PB_LOGI("%s %s -> %d",json ? "POST" : "GET",url,status);
    if (status>0)
    {
        int result=take_response(session,response,length);
        if (result<0) status=result;
    }
    webclient_close(session);
    return status;
}
int pb_http_get(const char *url,char **response,size_t *length) { return request(url,RT_NULL,RT_NULL,RT_NULL,response,length); }
int pb_http_post_json(const char *url,const char *json,char **response,size_t *length)
{
    if (!json) return -RT_EINVAL;
    return request(url,json,RT_NULL,RT_NULL,response,length);
}
int pb_http_post_json_identity(const char *url,const char *json,
                               const char *device_id,const char *client_id,
                               char **response,size_t *length)
{
    if (!json || !device_id || !client_id) return -RT_EINVAL;
    return request(url,json,device_id,client_id,response,length);
}
static void http_worker(void *argument)
{
    char *url=argument;
    char *body=RT_NULL;
    size_t length=0;
    int status=pb_http_get(url,&body,&length);
    rt_kprintf("HTTP status=%d url=%s\n",status,url);
    if (status>0 && body)
    {
        char preview[257];
        int received=length>256 ? 256 : (int)length;
        memcpy(preview,body,received); preview[received]=0;
        rt_kprintf("HTTP preview bytes=%d\n",received);
        for (int offset=0;offset<received;offset+=64)
        {
            char piece[65];
            int count=received-offset;
            if (count>64) count=64;
            memcpy(piece,preview+offset,count); piece[count]=0;
            rt_kprintf("%s",piece);
        }
        rt_kprintf("\n");
    }
    if (body) rt_free(body);
    rt_free(url);
}
static int command_http_get(int argc,char **argv)
{
    if (argc!=2 || strlen(argv[1])>512 || !url_supported(argv[1])) return -RT_EINVAL;
    char *url=rt_strdup(argv[1]);
    if (!url) return -RT_ENOMEM;
    rt_thread_t thread=rt_thread_create("pb_http",http_worker,url,16384,19,10);
    if (!thread) { rt_free(url); return -RT_ENOMEM; }
    return rt_thread_startup(thread);
}
MSH_CMD_EXPORT_ALIAS(command_http_get,pb_http_get,get HTTP(S) page preview in a worker thread);

