import { mount, signal, Text, View } from "nsh";
import { Button } from "nsh/base";
import { Window } from "nsh/desktop";

function App() {
  const count = signal(0);
  return (
    <View style={{ flexDirection: "column" }}>
      <Text>Count {count()}</Text>
      <Button onPress={() => count.set(count() + 1)}>Add</Button>
    </View>
  );
}

mount(() => <Window title="Native counter">{App}</Window>);
