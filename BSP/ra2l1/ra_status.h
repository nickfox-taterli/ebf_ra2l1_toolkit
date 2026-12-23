/* 统一的返回码. 0 是成功, 负数是各种失败. */
#ifndef RA_STATUS_H
#define RA_STATUS_H

typedef enum {
    RA_OK = 0,
    RA_ERR_PARAM = -1,    /* 参数不合法 */
    RA_ERR_STATE = -2,    /* 当前状态下不允许这个操作 */
    RA_ERR_TIMEOUT = -3,  /* 等到超时 */
    RA_ERR_IO = -4,       /* 外设报错, 比如收到 NACK, 帧错误 */
    RA_ERR_BUSY = -5,     /* 资源被占着 */
    RA_ERR_NOSYS = -6,    /* 没有这个事件或者能力 */
    RA_ERR_OVERFLOW = -7, /* 缓冲区溢出 */
} ra_status_t;

#endif
