/* SPDX-License-Identifier: MPL-2.0 */
#ifndef GP_MEDIA_FEEDBACK_WIRE_H
#define GP_MEDIA_FEEDBACK_WIRE_H

/* Optional CDC request. Empty query; reply is LE epoch, LE refresh generation,
 * one status byte and three zero reserved bytes. Header echoes token/request. */
#define GP_CAP_MEDIA_FEEDBACK 0x40000000u
#define GP_CAP_MEDIA_CLOCK 0x20000000u /* Existing clock query/reply, read-only on the native owner. */
#define GP_MEDIA_FEEDBACK_QUERY 11u
#define GP_MEDIA_FEEDBACK_REPLY 12u
#define GP_MEDIA_FEEDBACK_SIZE 12u
enum gp_media_feedback_status { GP_MEDIA_WAITING, GP_MEDIA_STREAMING, GP_MEDIA_FAULT };

#endif
