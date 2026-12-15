/* Copyright (C) 2026 aKpobzwviq
 * SPDX-License-Identifier: GPL-3.0-only
 */

#include "minecraft/server-ping.h"

#include <gio/gio.h>
#include <string.h>

typedef struct
{
  GMainLoop *loop;
  NuvashaLauncherServerStatus *status;
  GError *error;
} PingWait;

static void
on_ping_done (GObject *source G_GNUC_UNUSED, GAsyncResult *result, gpointer user_data)
{
  PingWait *wait = user_data;

  wait->status = nuvashalauncher_server_ping_finish (result, &wait->error);
  g_main_loop_quit (wait->loop);
}

static NuvashaLauncherServerStatus *
run_ping (const char *address)
{
  PingWait wait = { .loop = g_main_loop_new (NULL, FALSE) };
  NuvashaLauncherTaskScope *scope =
    nuvashalauncher_server_ping_async (address, on_ping_done, &wait);

  g_main_loop_run (wait.loop);
  nuvashalauncher_task_scope_unref (scope);
  g_main_loop_unref (wait.loop);
  g_assert_no_error (wait.error);
  g_assert_nonnull (wait.status);
  return wait.status;
}

static void
test_invalid_addresses_return_offline (void)
{
  static const char * const bad_addresses[] = {
    "",
    "   ",
    ":25565",
    "[::1",
    "[::1]garbage",
    "[::1]:",
    "127.0.0.1:0",
    "127.0.0.1:65536",
    "127.0.0.1:notaport"
  };

  for (gsize i = 0; i < G_N_ELEMENTS (bad_addresses); i++)
    {
      g_autoptr (NuvashaLauncherServerStatus) status = run_ping (bad_addresses[i]);
      g_assert_false (status->online);
      g_assert_cmpint (status->players_online, ==, -1);
      g_assert_cmpint (status->players_max, ==, -1);
      g_assert_null (status->icon_b64);
    }
}

static void
append_varint (GByteArray *buf, guint32 value)
{
  do
    {
      guint8 byte = (guint8) (value & 0x7F);
      value >>= 7;
      if (value != 0)
        byte |= 0x80;
      g_byte_array_append (buf, &byte, 1);
    }
  while (value != 0);
}

static gboolean
read_varint (GInputStream *in, guint32 *out)
{
  guint32 value = 0;
  int shift = 0;

  while (shift < 35)
    {
      guint8 b = 0;
      gsize nread = 0;
      if (!g_input_stream_read_all (in, &b, 1, &nread, NULL, NULL) || nread != 1)
        return FALSE;
      value |= (guint32) (b & 0x7F) << shift;
      if ((b & 0x80) == 0)
        {
          *out = value;
          return TRUE;
        }
      shift += 7;
    }
  return FALSE;
}

static gboolean
read_packet (GInputStream *in, GByteArray **out_payload)
{
  guint32 len = 0;
  if (!read_varint (in, &len) || len > 65536)
    return FALSE;

  GByteArray *buf = g_byte_array_sized_new (len);
  g_byte_array_set_size (buf, len);
  gsize nread = 0;
  if (!g_input_stream_read_all (in, buf->data, len, &nread, NULL, NULL) || nread != len)
    {
      g_byte_array_unref (buf);
      return FALSE;
    }
  *out_payload = buf;
  return TRUE;
}

static gboolean
on_mock_slp_connection (GThreadedSocketService *service G_GNUC_UNUSED,
                        GSocketConnection      *connection,
                        GObject                *source_object G_GNUC_UNUSED,
                        gpointer                user_data G_GNUC_UNUSED)
{
  GInputStream *in = g_io_stream_get_input_stream (G_IO_STREAM (connection));
  GOutputStream *out = g_io_stream_get_output_stream (G_IO_STREAM (connection));
  g_autoptr (GByteArray) handshake = NULL;
  g_autoptr (GByteArray) status_req = NULL;
  g_autoptr (GByteArray) ping_req = NULL;

  /* 1. Read handshake + status request packets. */
  if (!read_packet (in, &handshake) || !read_packet (in, &status_req))
    return TRUE;

  /* 2. Send status response (packet ID 0x00 + VarInt string JSON). */
  const char *json =
    "{\"version\":{\"name\":\"1.21.4\",\"protocol\":769},"
    "\"players\":{\"max\":100,\"online\":42},"
    "\"favicon\":\"data:image/png;base64,iVBORw0KGgo=\"}";
  g_autoptr (GByteArray) body = g_byte_array_new ();
  append_varint (body, 0x00);
  append_varint (body, (guint32) strlen (json));
  g_byte_array_append (body, (const guint8 *) json, (guint) strlen (json));

  g_autoptr (GByteArray) frame = g_byte_array_new ();
  append_varint (frame, body->len);
  g_byte_array_append (frame, body->data, body->len);
  if (!g_output_stream_write_all (out, frame->data, frame->len, NULL, NULL, NULL))
    return TRUE;

  /* 3. Read ping request (packet ID 0x01 + 8-byte timestamp) and echo it back. */
  if (read_packet (in, &ping_req) && ping_req->len == 9 && ping_req->data[0] == 0x01)
    {
      g_autoptr (GByteArray) pong = g_byte_array_new ();
      append_varint (pong, ping_req->len);
      g_byte_array_append (pong, ping_req->data, ping_req->len);
      g_output_stream_write_all (out, pong->data, pong->len, NULL, NULL, NULL);
    }

  return TRUE;
}

static void
test_loopback_slp_ping_succeeds (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GSocketService) service = g_threaded_socket_service_new (4);
  g_autoptr (GInetAddress) lo = g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
  g_autoptr (GSocketAddress) bind_addr = g_inet_socket_address_new (lo, 0);
  g_autoptr (GSocketAddress) effective = NULL;

  g_assert_true (g_socket_listener_add_address (G_SOCKET_LISTENER (service),
                                                bind_addr,
                                                G_SOCKET_TYPE_STREAM,
                                                G_SOCKET_PROTOCOL_TCP,
                                                NULL, &effective, &error));
  g_assert_no_error (error);
  guint16 port = g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (effective));
  g_assert_cmpuint (port, >, 0);

  g_signal_connect (service, "run", G_CALLBACK (on_mock_slp_connection), NULL);
  g_socket_service_start (service);

  g_autofree char *address = g_strdup_printf ("127.0.0.1:%u", port);
  g_autoptr (NuvashaLauncherServerStatus) status = run_ping (address);

  g_assert_true (status->online);
  g_assert_cmpint (status->players_online, ==, 42);
  g_assert_cmpint (status->players_max, ==, 100);
  g_assert_cmpint (status->ping_ms, >=, 0);
  g_assert_cmpstr (status->icon_b64, ==, "iVBORw0KGgo=");

  g_socket_service_stop (service);
}

static void
test_explicit_server_port (void)
{
  g_autofree char *host = NULL;
  g_autofree char *target = NULL;
  guint16 port;
  guint16 target_port;
  gboolean explicit_port;

  g_assert_true (nuvashalauncher_server_parse_address (
    "[::1]:25570", &host, &port, &explicit_port));
  g_assert_true (explicit_port);
  g_assert_cmpstr (host, ==, "::1");
  target = nuvashalauncher_server_resolve_host (
    host, port, explicit_port, NULL, &target_port);
  g_assert_cmpstr (target, ==, "::1");
  g_assert_cmpuint (target_port, ==, 25570);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/core/server-ping/invalid-addresses", test_invalid_addresses_return_offline);
  g_test_add_func ("/core/server-ping/loopback-slp", test_loopback_slp_ping_succeeds);
  g_test_add_func ("/core/server-ping/explicit-port", test_explicit_server_port);
  return g_test_run ();
}
