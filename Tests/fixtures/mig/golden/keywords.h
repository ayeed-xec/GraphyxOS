#ifndef	_mig_keywords_user_
#define	_mig_keywords_user_

/* Module mig_keywords */

#include <string.h>
#include <mach/ndr.h>
#include <mach/boolean.h>
#include <mach/kern_return.h>
#include <mach/notify.h>
#include <mach/mach_types.h>
#include <mach/message.h>
#include <mach/mig_errors.h>
#include <mach/port.h>
	
/* BEGIN VOUCHER CODE */

#ifndef KERNEL
#if defined(__has_include)
#if __has_include(<mach/mig_voucher_support.h>)
#ifndef USING_VOUCHERS
#define USING_VOUCHERS
#endif
#ifndef __VOUCHER_FORWARD_TYPE_DECLS__
#define __VOUCHER_FORWARD_TYPE_DECLS__
#ifdef __cplusplus
extern "C" {
#endif
#ifndef __VOUCHER_FOWARD_TYPE_DECLS_SINGLE_ATTR
#define __VOUCHER_FOWARD_TYPE_DECLS_SINGLE_ATTR __unsafe_indexable
#endif
	extern boolean_t voucher_mach_msg_set(mach_msg_header_t * msg) __attribute__((weak_import));
#ifdef __cplusplus
}
#endif
#endif // __VOUCHER_FORWARD_TYPE_DECLS__
#endif // __has_include(<mach/mach_voucher_types.h>)
#endif // __has_include
#endif // !KERNEL
	
/* END VOUCHER CODE */

	
/* BEGIN MIG_STRNCPY_ZEROFILL CODE */

#if defined(__has_include)
#if __has_include(<mach/mig_strncpy_zerofill_support.h>)
#ifndef USING_MIG_STRNCPY_ZEROFILL
#define USING_MIG_STRNCPY_ZEROFILL
#endif
#ifndef __MIG_STRNCPY_ZEROFILL_FORWARD_TYPE_DECLS__
#define __MIG_STRNCPY_ZEROFILL_FORWARD_TYPE_DECLS__
#ifdef __cplusplus
extern "C" {
#endif
#ifndef __MIG_STRNCPY_ZEROFILL_FORWARD_TYPE_DECLS_CSTRING_ATTR
#define __MIG_STRNCPY_ZEROFILL_FORWARD_TYPE_DECLS_CSTRING_COUNTEDBY_ATTR(C) __unsafe_indexable
#endif
	extern int mig_strncpy_zerofill(char * dest, const char * src, int len) __attribute__((weak_import));
#ifdef __cplusplus
}
#endif
#endif /* __MIG_STRNCPY_ZEROFILL_FORWARD_TYPE_DECLS__ */
#endif /* __has_include(<mach/mig_strncpy_zerofill_support.h>) */
#endif /* __has_include */
	
/* END MIG_STRNCPY_ZEROFILL CODE */


#ifdef AUTOTEST
#ifndef FUNCTION_PTR_T
#define FUNCTION_PTR_T
typedef void (*function_ptr_t)(mach_port_t, char *, mach_msg_type_number_t);
typedef struct {
        char            * name;
        function_ptr_t  function;
} function_table_entry;
typedef function_table_entry   *function_table_t;
#endif /* FUNCTION_PTR_T */
#endif /* AUTOTEST */

#ifndef	mig_keywords_MSG_COUNT
#define	mig_keywords_MSG_COUNT	11
#endif	/* mig_keywords_MSG_COUNT */

#include <Availability.h>
#include <mach/std_types.h>
#include <mach/mig.h>
#include <mach/mig.h>
#include <mach/mach_types.h>
#include <kw_import.h>
#include "kw_uimport.h"
#include "kw_dimport.h"

#ifdef __BeforeMigUserHeader
__BeforeMigUserHeader
#endif /* __BeforeMigUserHeader */

#include <sys/cdefs.h>
__BEGIN_DECLS


/* Routine kw_scalars */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_scalars
(
	mach_port_t server,
	kw_bit_t bit,
	kw_boolean_t flag,
	kw_int8_t i8,
	kw_int16_t i16,
	kw_int32_t i32,
	kw_int64_t i64,
	kw_real32_t r32,
	kw_real64_t r64,
	kw_char_t ch,
	kw_byte_t by,
	kw_unstructured_t raw,
	int32_t *both
);

/* Routine kw_ports */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_ports
(
	mach_port_t server,
	kw_move_receive_t rcv,
	kw_copy_send_t cps,
	kw_make_send_t mks,
	kw_move_send_t mvs,
	kw_make_send_once_t mko,
	kw_move_send_once_t mvo,
	kw_port_name_t nm,
	kw_poly_t poly,
	mach_msg_type_name_t polyPoly,
	kw_copy_or_make_t cm,
	kw_port_receive_t *prcv,
	kw_port_send_t *psnd,
	kw_port_send_once_t *pso,
	kw_polymorphic_t *ppoly,
	mach_msg_type_name_t *ppolyPoly
);

/* Routine kw_arrays */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_arrays
(
	mach_port_t server,
	kw_fixed_t fixed,
	kw_bounded_t bounded,
	mach_msg_type_number_t boundedCnt,
	kw_bounded_t same,
	kw_ool_t ool,
	mach_msg_type_number_t oolCnt,
	kw_ool_t copied,
	mach_msg_type_number_t copiedCnt,
	kw_ool_t maybe,
	mach_msg_type_number_t maybeCnt,
	boolean_t maybeDealloc,
	kw_ports_t ports,
	mach_msg_type_number_t portsCnt,
	kw_struct_t st,
	kw_name_t name,
	kw_path_t path,
	kw_ool_t *back,
	mach_msg_type_number_t *backCnt,
	kw_bounded_t counted,
	mach_msg_type_number_t *countedCnt,
	kw_ool_t *kept,
	mach_msg_type_number_t *keptCnt
);

/* Routine kw_translated */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_translated
(
	mach_port_t server,
	mach_port_t object,
	kw_user_int_t split,
	kw_native_t *native,
	kw_value_t value
);

/* Routine kw_special */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_special
(
	mach_port_t server,
	mach_port_t reply,
	natural_t wait,
	mach_msg_options_t option|MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),
	security_token_t *token,
	audit_token_t *audit,
	int32_t *uimpl
);

/* Routine kw_tokens */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_tokens
(
	mach_port_t server,
	mach_port_t ureply,
	security_token_t *usec,
	audit_token_t *uaudit,
	natural_t send
);

/* Routine kw_sreply */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_sreply
(
	mach_port_t server
);

/* Routine kw_waits */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_waits
(
	mach_port_t server
);

/* SimpleRoutine kw_sends */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_sends
(
	mach_port_t server,
	kern_return_t result
);

/* Routine kw_plain */
#ifdef	mig_external
mig_external
#else
extern
#endif	/* mig_external */
kern_return_t kw_user_kw_plain
(
	mach_port_t server,
	int32_t *done
);

__END_DECLS

/********************** Caution **************************/
/* The following data types should be used to calculate  */
/* maximum message sizes only. The actual message may be */
/* smaller, and the position of the arguments within the */
/* message layout may vary from what is presented here.  */
/* For example, if any of the arguments are variable-    */
/* sized, and less than the maximum is sent, the data    */
/* will be packed tight in the actual message to reduce  */
/* the presence of holes.                                */
/********************** Caution **************************/

/* typedefs for all requests */

#ifndef __Request__mig_keywords_subsystem__defined
#define __Request__mig_keywords_subsystem__defined

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kw_bit_t bit;
		char bitPad[3];
		kw_boolean_t flag;
		kw_int8_t i8;
		char i8Pad[3];
		kw_int16_t i16;
		char i16Pad[2];
		kw_int32_t i32;
		kw_int64_t i64;
		kw_real32_t r32;
		kw_real64_t r64;
		kw_char_t ch;
		char chPad[3];
		kw_byte_t by;
		char byPad[3];
		kw_unstructured_t raw;
		int32_t both;
	} __Request__kw_scalars_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		/* start of the kernel processed data */
		mach_msg_body_t msgh_body;
		mach_msg_port_descriptor_t rcv;
		mach_msg_port_descriptor_t cps;
		mach_msg_port_descriptor_t mks;
		mach_msg_port_descriptor_t mvs;
		mach_msg_port_descriptor_t mko;
		mach_msg_port_descriptor_t mvo;
		mach_msg_port_descriptor_t poly;
		mach_msg_port_descriptor_t cm;
		/* end of the kernel processed data */
		NDR_record_t NDR;
		kw_port_name_t nm;
	} __Request__kw_ports_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		/* start of the kernel processed data */
		mach_msg_body_t msgh_body;
		mach_msg_ool_descriptor_t ool;
		mach_msg_ool_descriptor_t copied;
		mach_msg_ool_descriptor_t maybe;
		mach_msg_ool_ports_descriptor_t ports;
		/* end of the kernel processed data */
		NDR_record_t NDR;
		kw_fixed_t fixed;
		mach_msg_type_number_t boundedCnt;
		int32_t bounded[16];
		int32_t same[16];
		mach_msg_type_number_t oolCnt;
		mach_msg_type_number_t copiedCnt;
		mach_msg_type_number_t maybeCnt;
		mach_msg_type_number_t portsCnt;
		kw_struct_t st;
		kw_name_t name;
		mach_msg_type_number_t pathOffset; /* MiG doesn't use it */
		mach_msg_type_number_t pathCnt;
		char path[1024];
		mach_msg_type_number_t countedCnt;
	} __Request__kw_arrays_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		/* start of the kernel processed data */
		mach_msg_body_t msgh_body;
		mach_msg_port_descriptor_t object;
		/* end of the kernel processed data */
		NDR_record_t NDR;
		kw_server_int_t split;
		kw_native_t native;
		kw_value_t value;
	} __Request__kw_translated_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
	} __Request__kw_special_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
	} __Request__kw_tokens_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
	} __Request__kw_sreply_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
	} __Request__kw_waits_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t result;
	} __Request__kw_sends_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
	} __Request__kw_plain_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif
#endif /* !__Request__mig_keywords_subsystem__defined */

/* union of all requests */

#ifndef __RequestUnion__kw_user_mig_keywords_subsystem__defined
#define __RequestUnion__kw_user_mig_keywords_subsystem__defined
union __RequestUnion__kw_user_mig_keywords_subsystem {
	__Request__kw_scalars_t Request_kw_user_kw_scalars;
	__Request__kw_ports_t Request_kw_user_kw_ports;
	__Request__kw_arrays_t Request_kw_user_kw_arrays;
	__Request__kw_translated_t Request_kw_user_kw_translated;
	__Request__kw_special_t Request_kw_user_kw_special;
	__Request__kw_tokens_t Request_kw_user_kw_tokens;
	__Request__kw_sreply_t Request_kw_user_kw_sreply;
	__Request__kw_waits_t Request_kw_user_kw_waits;
	__Request__kw_sends_t Request_kw_user_kw_sends;
	__Request__kw_plain_t Request_kw_user_kw_plain;
};
#endif /* !__RequestUnion__kw_user_mig_keywords_subsystem__defined */
/* typedefs for all replies */

#ifndef __Reply__mig_keywords_subsystem__defined
#define __Reply__mig_keywords_subsystem__defined

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
		int32_t both;
	} __Reply__kw_scalars_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		/* start of the kernel processed data */
		mach_msg_body_t msgh_body;
		mach_msg_port_descriptor_t prcv;
		mach_msg_port_descriptor_t psnd;
		mach_msg_port_descriptor_t pso;
		mach_msg_port_descriptor_t ppoly;
		/* end of the kernel processed data */
	} __Reply__kw_ports_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		/* start of the kernel processed data */
		mach_msg_body_t msgh_body;
		mach_msg_ool_descriptor_t back;
		mach_msg_ool_descriptor_t kept;
		/* end of the kernel processed data */
		NDR_record_t NDR;
		mach_msg_type_number_t backCnt;
		mach_msg_type_number_t countedCnt;
		int32_t counted[16];
		mach_msg_type_number_t keptCnt;
	} __Reply__kw_arrays_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
	} __Reply__kw_translated_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
	} __Reply__kw_special_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
	} __Reply__kw_tokens_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
	} __Reply__kw_sreply_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
	} __Reply__kw_waits_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
	} __Reply__kw_sends_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif

#ifdef  __MigPackStructs
#pragma pack(push, 4)
#endif
	typedef struct {
		mach_msg_header_t Head;
		NDR_record_t NDR;
		kern_return_t RetCode;
		int32_t done;
	} __Reply__kw_plain_t __attribute__((unused));
#ifdef  __MigPackStructs
#pragma pack(pop)
#endif
#endif /* !__Reply__mig_keywords_subsystem__defined */

/* union of all replies */

#ifndef __ReplyUnion__kw_user_mig_keywords_subsystem__defined
#define __ReplyUnion__kw_user_mig_keywords_subsystem__defined
union __ReplyUnion__kw_user_mig_keywords_subsystem {
	__Reply__kw_scalars_t Reply_kw_user_kw_scalars;
	__Reply__kw_ports_t Reply_kw_user_kw_ports;
	__Reply__kw_arrays_t Reply_kw_user_kw_arrays;
	__Reply__kw_translated_t Reply_kw_user_kw_translated;
	__Reply__kw_special_t Reply_kw_user_kw_special;
	__Reply__kw_tokens_t Reply_kw_user_kw_tokens;
	__Reply__kw_sreply_t Reply_kw_user_kw_sreply;
	__Reply__kw_waits_t Reply_kw_user_kw_waits;
	__Reply__kw_sends_t Reply_kw_user_kw_sends;
	__Reply__kw_plain_t Reply_kw_user_kw_plain;
};
#endif /* !__RequestUnion__kw_user_mig_keywords_subsystem__defined */

#ifndef subsystem_to_name_map_mig_keywords
#define subsystem_to_name_map_mig_keywords \
    { "kw_scalars", 4200 },\
    { "kw_ports", 4201 },\
    { "kw_arrays", 4202 },\
    { "kw_translated", 4203 },\
    { "kw_special", 4204 },\
    { "kw_tokens", 4205 },\
    { "kw_sreply", 4207 },\
    { "kw_waits", 4208 },\
    { "kw_sends", 4209 },\
    { "kw_plain", 4210 }
#endif

#ifdef __AfterMigUserHeader
__AfterMigUserHeader
#endif /* __AfterMigUserHeader */

#endif	 /* _mig_keywords_user_ */
