#include "card_format.h"

#include <cstring>
#include <gio/gio.h>

// The card is formatted by UDisks, the service that a desktop's own disk tools use: it knows
// who may do it, and asks for a password where one is needed. What a Recon reads: FAT32 in one
// part, on the older kind of partition map (dos), from 4 MB in, as cards are made for.

typedef enum { GONE, LOCKED, DENIED, BUSY, OTHER } Why;
static const gchar* const why_names[] = {"gone", "locked", "denied", "busy", "other"};

G_DEFINE_QUARK(card-format, card_format)

typedef struct {
  gchar* path;  // of the whole card, as UDisks has it
  guint64 size;
} Card;

static void card_free(gpointer data) {
  Card* card = static_cast<Card*>(data);
  g_free(card->path);
  g_free(card);
}

// One call to UDisks, however long it takes. Takes args.
static GVariant* ask(GDBusConnection* bus, const gchar* path, const gchar* what,
                     const gchar* method, GVariant* args, const gchar* type,
                     GError** error) {
  g_autofree gchar* iface = strchr(what, '.') != nullptr
                                ? g_strdup(what)
                                : g_strconcat("org.freedesktop.UDisks2.", what, nullptr);
  return g_dbus_connection_call_sync(
      bus, "org.freedesktop.UDisks2", path, iface, method, args,
      type != nullptr ? G_VARIANT_TYPE(type) : nullptr,
      G_DBUS_CALL_FLAGS_ALLOW_INTERACTIVE_AUTHORIZATION, G_MAXINT, nullptr, error);
}

static GVariant* no_options() { return g_variant_new("a{sv}", nullptr); }

// What is opened of the card let go: every part of it that has a place in the file system.
static gboolean let_go(GDBusConnection* bus, const gchar* card, GError** error) {
  g_autoptr(GVariant) all =
      ask(bus, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager",
          "GetManagedObjects", nullptr, "(a{oa{sa{sv}}})", error);
  if (all == nullptr) return FALSE;
  g_autoptr(GVariant) objects = g_variant_get_child_value(all, 0);
  GVariantIter i;
  const gchar* path;
  GVariant* is;
  g_variant_iter_init(&i, objects);
  while (g_variant_iter_next(&i, "{&o@a{sa{sv}}}", &path, &is)) {
    g_autoptr(GVariant) ifaces = is;
    g_autoptr(GVariant) part = g_variant_lookup_value(
        ifaces, "org.freedesktop.UDisks2.Partition", G_VARIANT_TYPE_VARDICT);
    g_autoptr(GVariant) files = g_variant_lookup_value(
        ifaces, "org.freedesktop.UDisks2.Filesystem", G_VARIANT_TYPE_VARDICT);
    const gchar* table = "";
    if (part != nullptr) g_variant_lookup(part, "Table", "&o", &table);
    if (files == nullptr || (strcmp(path, card) != 0 && strcmp(table, card) != 0)) continue;
    g_autoptr(GVariant) at =
        g_variant_lookup_value(files, "MountPoints", G_VARIANT_TYPE("aay"));
    if (at == nullptr || g_variant_n_children(at) == 0) continue;
    g_autoptr(GVariant) done = ask(bus, path, "Filesystem", "Unmount",
                                   g_variant_new("(@a{sv})", no_options()), nullptr, error);
    if (done == nullptr) return FALSE;
  }
  return TRUE;
}

// Why not, when the card is not (any more) the one that was asked about, or not to be written.
static gboolean look(GDBusConnection* bus, const Card* card, GError** error) {
  g_autoptr(GVariant) r =
      ask(bus, card->path, "org.freedesktop.DBus.Properties", "GetAll",
          g_variant_new("(s)", "org.freedesktop.UDisks2.Block"), "(a{sv})", error);
  if (r == nullptr) return FALSE;
  g_autoptr(GVariant) is = g_variant_get_child_value(r, 0);
  guint64 size = 0;
  gboolean locked = FALSE, system = TRUE;
  g_variant_lookup(is, "Size", "t", &size);
  g_variant_lookup(is, "ReadOnly", "b", &locked);
  g_variant_lookup(is, "HintSystem", "b", &system);
  if (size == 0 || size != card->size) {
    g_set_error(error, card_format_quark(), GONE, "the card is not there any more");
  } else if (system) {
    g_set_error(error, card_format_quark(), DENIED, "this computer takes it for a disk of its own");
  } else if (locked) {
    g_set_error(error, card_format_quark(), LOCKED, "the card is locked");
  } else {
    return TRUE;
  }
  return FALSE;
}

static gboolean format(const Card* card, GError** error) {
  g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, error);
  if (bus == nullptr || !look(bus, card, error) || !let_go(bus, card->path, error)) return FALSE;
  g_autoptr(GVariant) map = ask(bus, card->path, "Block", "Format",
                                g_variant_new("(s@a{sv})", "dos", no_options()), nullptr, error);
  if (map == nullptr) return FALSE;
  g_autoptr(GVariant) made = ask(
      bus, card->path, "PartitionTable", "CreatePartition",
      g_variant_new("(ttss@a{sv})", static_cast<guint64>(4 << 20), static_cast<guint64>(0), "0x0c", "", no_options()),
      "(o)", error);
  if (made == nullptr) return FALSE;
  const gchar* part;
  g_variant_get(made, "(&o)", &part);
  GVariantBuilder how;
  g_variant_builder_init(&how, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&how, "{sv}", "label", g_variant_new_string("RECON"));
  g_autoptr(GVariant) fat =
      ask(bus, part, "Block", "Format", g_variant_new("(sa{sv})", "vfat", &how), nullptr, error);
  if (fat == nullptr) return FALSE;
  // opened, for the app to write to; a desktop that does that by itself has done it already
  g_autoptr(GVariant) at = ask(bus, part, "Filesystem", "Mount",
                               g_variant_new("(@a{sv})", no_options()), nullptr, nullptr);
  return TRUE;
}

static void format_thread(GTask* task, gpointer source, gpointer data, GCancellable* cancel) {
  GError* error = nullptr;
  if (format(static_cast<Card*>(data), &error)) {
    g_task_return_boolean(task, TRUE);
  } else {
    g_task_return_error(task, error);
  }
}

// The app is told, in its own codes and UDisks' words.
static void format_done(GObject* source, GAsyncResult* result, gpointer user_data) {
  g_autoptr(FlMethodCall) call = FL_METHOD_CALL(user_data);
  g_autoptr(GError) error = nullptr;
  if (g_task_propagate_boolean(G_TASK(result), &error)) {
    fl_method_call_respond_success(call, nullptr, nullptr);
    return;
  }
  Why why = OTHER;
  g_autofree gchar* said = nullptr;
  if (error->domain == card_format_quark()) {
    why = static_cast<Why>(error->code);
  } else {
    g_autofree gchar* name = g_dbus_error_get_remote_error(error);
    g_dbus_error_strip_remote_error(error);
    const gchar* n = name != nullptr ? name : "";
    if (strstr(n, "UDisks2.Error.NotAuthorized") != nullptr) {
      why = DENIED;
      said = g_strdup("this computer did not allow it");
    } else if (strstr(n, "UDisks2.Error.DeviceBusy") != nullptr || strstr(error->message, "resource busy") != nullptr) {
      why = BUSY;
      said = g_strdup("something has the card open");
    } else if (strstr(n, "ServiceUnknown") != nullptr || strstr(n, "NameHasNoOwner") != nullptr || strstr(n, "Spawn") != nullptr) {
      said = g_strdup("this computer has no UDisks, which does it");
    } else if (strstr(n, "UnknownObject") != nullptr || strstr(n, "UnknownInterface") != nullptr || strstr(n, "UnknownMethod") != nullptr) {
      why = GONE;
      said = g_strdup("the card is not there any more");
    }
  }
  fl_method_call_respond_error(call, why_names[why], said != nullptr ? said : error->message, nullptr, nullptr);
}

void card_format(FlMethodCall* call) {
  FlValue* args = fl_method_call_get_args(call);
  gboolean map = args != nullptr && fl_value_get_type(args) == FL_VALUE_TYPE_MAP;
  FlValue* disk = map ? fl_value_lookup_string(args, "disk") : nullptr;
  FlValue* size = map ? fl_value_lookup_string(args, "size") : nullptr;
  const gchar* at = disk != nullptr && fl_value_get_type(disk) == FL_VALUE_TYPE_STRING
                        ? fl_value_get_string(disk)
                        : "";
  // a whole disk and nothing else: /dev/sdb, /dev/mmcblk0
  if (!g_regex_match_simple("^/dev/(sd[a-z]+|mmcblk[0-9]+)$", at, G_REGEX_DEFAULT, G_REGEX_MATCH_DEFAULT) ||
      size == nullptr || fl_value_get_type(size) != FL_VALUE_TYPE_INT) {
    fl_method_call_respond_error(call, "other", "that is no card", nullptr, nullptr);
    return;
  }
  Card* card = g_new0(Card, 1);
  card->path = g_strconcat("/org/freedesktop/UDisks2/block_devices/", at + strlen("/dev/"), nullptr);
  card->size = static_cast<guint64>(fl_value_get_int(size));
  g_autoptr(GTask) task = g_task_new(nullptr, nullptr, format_done, g_object_ref(call));
  g_task_set_task_data(task, card, card_free);
  g_task_run_in_thread(task, format_thread);
}
