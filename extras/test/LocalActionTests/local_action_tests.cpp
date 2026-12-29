// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <simple_time.h>
#include <timer_mock.h>
#include <supla/local_action.h>
#include <supla/action_handler.h>
#include <supla/condition.h>
#include <supla/control/virtual_relay.h>
#include <supla/events.h>

#include <chrono>
#include <future>
#include <thread>

class ActionHandlerMock : public Supla::ActionHandler {
 public:
  MOCK_METHOD(void, handleAction, (int, int), (override));
};

TEST(LocalActionTests, TwoItemsTests) {
  auto b1 = new Supla::LocalAction;
  auto b2 = new Supla::LocalAction;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;

  int action1 = 1;
  int action2 = 2;
  int action3 = 3;
  int action4 = 4;
  int action5 = 5;
  int event1 = 11;
  int event2 = 12;
  int event3 = 13;

  EXPECT_CALL(mock1, handleAction(event1, action1));
  EXPECT_CALL(mock1, handleAction(event1, action3));
  EXPECT_CALL(mock2, handleAction(event3, action1));
  EXPECT_CALL(mock1, handleAction(event2, action2));
  EXPECT_CALL(mock1, handleAction(event2, action4));
  EXPECT_CALL(mock1, handleAction(event2, action5));
  EXPECT_CALL(mock2, handleAction(event1, action1));
  EXPECT_CALL(mock2, handleAction(event2, action2));

  b1->addAction(action1, mock1, event1);
  b1->addAction(action2, mock1, event2);
  b1->addAction(action3, mock1, event1);
  b1->addAction(action4, mock1, event2);
  b1->addAction(action5, mock1, event2);
  b1->addAction(action1, mock2, event3);
  b2->addAction(action1, mock2, event1);
  b2->addAction(action2, mock2, event2);
  b1->runAction(event1);
  b1->runAction(event3);
  b1->runAction(event2);

  b2->runAction(event1);

  EXPECT_TRUE(b1->isEventAlreadyUsed(event1, false));
  EXPECT_TRUE(b2->isEventAlreadyUsed(event2, false));

  EXPECT_FALSE(b1->isEventAlreadyUsed(432, false));
  EXPECT_FALSE(b2->isEventAlreadyUsed(event3, false));

  delete b1;

  b2->runAction(event2);

  delete b2;
}

TEST(LocalActionTests, FourItemsTestsNoCalls) {
  auto b1 = new Supla::LocalAction;
  auto b2 = new Supla::LocalAction;
  auto b3 = new Supla::LocalAction;
  auto b4 = new Supla::LocalAction;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  ActionHandlerMock mock3;
  ActionHandlerMock mock4;

  EXPECT_CALL(mock1, handleAction).Times(0);
  EXPECT_CALL(mock2, handleAction).Times(0);
  EXPECT_CALL(mock3, handleAction).Times(0);
  EXPECT_CALL(mock4, handleAction).Times(0);

  int action1 = 1;
  int action2 = 2;
  int action3 = 3;
  int action4 = 4;
  int event1 = 11;
  int event2 = 12;
  int event3 = 13;
  int event4 = 14;

  b4->addAction(action4, mock4, event4);
  b3->addAction(action3, mock3, event3);
  b1->addAction(action1, mock1, event1);
  b2->addAction(action2, mock2, event2);

  b1->runAction(event2);
  b1->runAction(event3);
  b1->runAction(event4);

  b2->runAction(event1);
  b2->runAction(event3);
  b2->runAction(event4);

  b3->runAction(event1);
  b3->runAction(event2);
  b3->runAction(event4);

  b4->runAction(event1);
  b4->runAction(event2);
  b4->runAction(event3);

  delete b1;
  delete b2;
  delete b3;
  delete b4;
}

TEST(LocalActionTests, FourItemsTestsWithCalls) {
  auto b1 = new Supla::LocalAction;
  auto b2 = new Supla::LocalAction;
  auto b3 = new Supla::LocalAction;
  auto b4 = new Supla::LocalAction;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  ActionHandlerMock mock3;
  ActionHandlerMock mock4;

  int action1 = 1;
  int action2 = 2;
  int action3 = 3;
  int action4 = 4;
  int event1 = 11;
  int event2 = 12;
  int event3 = 13;
  int event4 = 14;

  EXPECT_CALL(mock1, handleAction(event1, action1));
  EXPECT_CALL(mock2, handleAction(event2, action2));
  EXPECT_CALL(mock3, handleAction(event3, action3));
  EXPECT_CALL(mock4, handleAction(event4, action4));

  b4->addAction(action4, mock4, event4);
  b3->addAction(action3, mock3, event3);
  b1->addAction(action1, mock1, event1);
  b2->addAction(action2, mock2, event2);

  b1->runAction(event1);
  b1->runAction(event2);
  b1->runAction(event3);
  b1->runAction(event4);

  b2->runAction(event1);
  b2->runAction(event2);
  b2->runAction(event3);
  b2->runAction(event4);

  b3->runAction(event3);
  b3->runAction(event1);
  b3->runAction(event2);
  b3->runAction(event4);

  b4->runAction(event1);
  b4->runAction(event2);
  b4->runAction(event3);
  b4->runAction(event4);

  delete b1;
  delete b2;
  delete b3;
  delete b4;
}

TEST(LocalActionTests, ConfigModeDisableRestoresOnlyPreviouslyEnabledActions) {
  Supla::LocalAction trigger;
  ActionHandlerMock enabledHandler;
  ActionHandlerMock disabledHandler;
  ActionHandlerMock alwaysEnabledHandler;
  constexpr int event = 11;

  trigger.addAction(1, enabledHandler, event);
  trigger.addAction(2, disabledHandler, event);
  trigger.addAction(3, alwaysEnabledHandler, event, true);

  auto enabledClient = trigger.getHandlerForClient(&enabledHandler, event);
  auto disabledClient = trigger.getHandlerForClient(&disabledHandler, event);
  auto alwaysEnabledClient =
      trigger.getHandlerForClient(&alwaysEnabledHandler, event);
  ASSERT_NE(enabledClient, nullptr);
  ASSERT_NE(disabledClient, nullptr);
  ASSERT_NE(alwaysEnabledClient, nullptr);

  disabledClient->disable();
  enabledClient->disableForConfigMode();
  disabledClient->disableForConfigMode();
  alwaysEnabledClient->disableForConfigMode();

  EXPECT_FALSE(enabledClient->isEnabled());
  EXPECT_FALSE(disabledClient->isEnabled());
  EXPECT_TRUE(alwaysEnabledClient->isEnabled());

  enabledClient->restoreAfterConfigMode();
  disabledClient->restoreAfterConfigMode();
  alwaysEnabledClient->restoreAfterConfigMode();

  EXPECT_TRUE(enabledClient->isEnabled());
  EXPECT_FALSE(disabledClient->isEnabled());
  EXPECT_TRUE(alwaysEnabledClient->isEnabled());
}

TEST(LocalActionTests, AllowListIsAdditionalAndEmptyListBlocksAllActions) {
  Supla::LocalAction trigger;
  ActionHandlerMock output;
  ActionHandlerMock unlock;
  ActionHandlerMock alwaysEnabled;

  trigger.addAction(10, output, 1);
  trigger.addAction(11, unlock, 1);
  trigger.addAction(12, alwaysEnabled, 1, true);

  EXPECT_CALL(output, handleAction(1, 10)).Times(1);
  EXPECT_CALL(unlock, handleAction(1, 11)).Times(1);
  EXPECT_CALL(alwaysEnabled, handleAction(1, 12)).Times(1);
  trigger.runAction(1);

  testing::Mock::VerifyAndClearExpectations(&output);
  testing::Mock::VerifyAndClearExpectations(&unlock);
  testing::Mock::VerifyAndClearExpectations(&alwaysEnabled);

  EXPECT_CALL(output, handleAction).Times(0);
  EXPECT_CALL(unlock, handleAction(1, 11));
  EXPECT_CALL(alwaysEnabled, handleAction).Times(0);
  trigger.runAction(1, {11});

  testing::Mock::VerifyAndClearExpectations(&output);
  testing::Mock::VerifyAndClearExpectations(&unlock);
  testing::Mock::VerifyAndClearExpectations(&alwaysEnabled);
  EXPECT_CALL(output, handleAction).Times(0);
  EXPECT_CALL(unlock, handleAction).Times(0);
  EXPECT_CALL(alwaysEnabled, handleAction).Times(0);
  trigger.runAction(1, {});
}

TEST(LocalActionTests, AllowListIsForwardedThroughChannelActionElements) {
  Supla::Control::VirtualRelay relay;
  ActionHandlerMock output;
  relay.addAction(10, output, Supla::ON_TURN_ON);

  EXPECT_CALL(output, handleAction(Supla::ON_TURN_ON, 10)).Times(2);
  relay.runAction(Supla::ON_TURN_ON);
  relay.runAction(Supla::ON_TURN_ON, {10});
}

TEST(LocalActionTests, RetiresExecutingRegistrationUntilDispatchReturns) {
  SuplaDeviceClass device;
  auto trigger = new Supla::LocalAction;
  testing::StrictMock<ActionHandlerMock> handler;
  trigger->addAction(1, handler, Supla::ON_CHANGE);
  trigger->addAction(2, handler, Supla::ON_CHANGE);
  EXPECT_CALL(handler, handleAction).WillOnce([&](int, int) {
    delete trigger;
    trigger = nullptr;
    // The registrations still exist, but their trigger is already gone.
    device.disableLocalActionsIfNeeded();
  });
  trigger->runAction(Supla::ON_CHANGE);
  EXPECT_EQ(trigger, nullptr);
  EXPECT_EQ(Supla::ActionHandlerClient::begin, nullptr);
}

TEST(LocalActionTests, RetiredEntriesReleaseDestroyedHandlerAndOwnedCondition) {
  Supla::LocalAction trigger;
  testing::StrictMock<ActionHandlerMock> callback;
  auto handler = new testing::StrictMock<ActionHandlerMock>;
  auto condition = OnLess(10);
  condition->setClient(handler);

  trigger.addAction(1, callback, Supla::ON_CHANGE);
  trigger.addAction(2, *handler, Supla::ON_CHANGE);
  trigger.addAction(3, *condition, Supla::ON_CHANGE);
  auto directEntry = trigger.getHandlerForClient(handler, Supla::ON_CHANGE);
  auto conditionEntry =
    trigger.getHandlerForClient(condition, Supla::ON_CHANGE);
  ASSERT_NE(directEntry, nullptr);
  ASSERT_NE(conditionEntry, nullptr);

  EXPECT_CALL(callback, handleAction).WillOnce([&](int, int) {
    Supla::LocalAction::DeleteActionsHandledBy(handler);
    delete handler;
    handler = nullptr;
    EXPECT_TRUE(directEntry->deletePending);
    EXPECT_EQ(directEntry->client, nullptr);
    EXPECT_TRUE(conditionEntry->deletePending);
    EXPECT_EQ(conditionEntry->client, condition);
  });
  trigger.runAction(Supla::ON_CHANGE);

  EXPECT_EQ(handler, nullptr);
  EXPECT_EQ(trigger.getHandlerForClient(&callback, Supla::ON_CHANGE),
            Supla::ActionHandlerClient::begin);
  ASSERT_NE(Supla::ActionHandlerClient::begin, nullptr);
  EXPECT_EQ(Supla::ActionHandlerClient::begin->next, nullptr);
}

TEST(LocalActionTests, TimerWaitsForActionAndCanDispatchNestedActions) {
  SimpleTime time;
  SuplaDeviceClass device;
  TimerMock platform;
  EXPECT_CALL(platform, initTimers());
  // Platform timers start before validation of the missing network interface.
  ASSERT_FALSE(device.begin());

  class Timer : public Supla::Timer {
   public:
    void onTimer() override {
      entered.set_value();
      trigger.runAction(Supla::ON_CHANGE);
    }
    std::promise<void> entered;
    Supla::LocalAction trigger;
  } timer;
  timer.startTimer();
  Supla::LocalAction first;
  auto &second = timer.trigger;
  testing::StrictMock<ActionHandlerMock> firstHandler;
  testing::StrictMock<ActionHandlerMock> secondHandler;
  testing::StrictMock<ActionHandlerMock> canceledHandler;
  std::promise<void> firstEntered;
  std::promise<void> workerStarted;
  auto firstReady = firstEntered.get_future();
  auto workerReady = workerStarted.get_future();
  auto timerReady = timer.entered.get_future();

  first.addAction(1, firstHandler, Supla::ON_CHANGE);
  second.addAction(2, secondHandler, Supla::ON_CHANGE);
  second.addAction(3, canceledHandler, Supla::ON_CHANGE);
  EXPECT_CALL(firstHandler, handleAction).WillOnce([&](int, int) {
    firstEntered.set_value();
    workerReady.wait();
    EXPECT_EQ(timerReady.wait_for(std::chrono::milliseconds(20)),
              std::future_status::timeout);
  });
  EXPECT_CALL(secondHandler, handleAction).WillOnce([&](int, int) {
    Supla::LocalAction::CancelDispatch(&second);
  });
  EXPECT_CALL(canceledHandler, handleAction).Times(0);

  std::thread worker([&] {
    firstReady.wait();
    workerStarted.set_value();
    device.onTimer();
  });
  first.runAction(Supla::ON_CHANGE);
  worker.join();
  timer.stopTimer();
}
