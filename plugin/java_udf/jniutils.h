#include <jni.h>
#include <stdlib.h>
#include <ctype.h>
#include <strings.h>
#include <mysql.h>
#include <mysql/plugin.h>
#include <m_ctype.h>

#ifdef __cplusplus
extern "C" {
#endif
	
jstring make_jstring(JNIEnv * jenv, const char *src_str, uint src_length, CHARSET_INFO *src_cs);

/* the following function is copied from sql_string.h */
uint32 copy_and_convert(char *to, uint32 to_length, CHARSET_INFO *to_cs,
			const char *from, uint32 from_length,
			CHARSET_INFO *from_cs, uint *errors);

/* the following datatype is copied from mysql_priv.h */
extern char *mysql_data_home;

#ifdef __cplusplus
}
#endif
