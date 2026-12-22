// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_CONTROL_BUTTON_LIST_H_
#define SRC_SUPLA_CONTROL_BUTTON_LIST_H_

namespace Supla {
namespace Control {
class Button;

namespace ButtonList {

template <typename Entry>
Entry *Append(Entry **head, Button *button) {
  while (*head) {
    head = &(*head)->next;
  }
  *head = new Entry;
  (*head)->button = button;
  return *head;
}

// A null filter selects all entries. The caller owns the buttons.
template <typename Entry, typename OnRemove>
bool Remove(Entry **head, Button *filter, OnRemove onRemove) {
  bool removed = false;
  while (*head) {
    auto entry = *head;
    if (filter && entry->button != filter) {
      head = &entry->next;
      continue;
    }
    *head = entry->next;
    onRemove(entry);
    delete entry;
    removed = true;
  }
  return removed;
}

}  // namespace ButtonList
}  // namespace Control
}  // namespace Supla

#endif  // SRC_SUPLA_CONTROL_BUTTON_LIST_H_
