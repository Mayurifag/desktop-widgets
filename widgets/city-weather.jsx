import { run } from "uebersicht";

const readCities = async () => {
  const cities = JSON.parse(
    await run('/bin/cat "$HOME/.config/ubersicht-widgets/cities.json"'),
  );
  return cities.map(({ name, latitude, longitude, timeZone }) => {
    if (!Number.isFinite(latitude) || !Number.isFinite(longitude))
      throw new Error("Invalid weather coordinates");
    const clock = new Intl.DateTimeFormat("en-GB", {
      timeZone,
      hour: "2-digit",
      minute: "2-digit",
      hourCycle: "h23",
    });
    return { name, latitude, longitude, clock };
  });
};

const forecastUrl = (cities) =>
  "https://api.open-meteo.com/v1/forecast" +
  `?latitude=${cities.map(({ latitude }) => latitude).join(",")}` +
  `&longitude=${cities.map(({ longitude }) => longitude).join(",")}` +
  "&current=temperature_2m,weather_code&temperature_unit=celsius&forecast_days=1";

const conditions = [
  [[0], "Clear"],
  [[1], "Mostly clear", "Fair"],
  [[2], "Partly cloudy", "Partly cldy"],
  [[3], "Overcast"],
  [[45, 48], "Fog"],
  [[51, 53, 55], "Drizzle"],
  [[56, 57], "Freezing drizzle", "Frz. drizzle"],
  [[61, 63, 65], "Rain"],
  [[66, 67], "Freezing rain", "Frz. rain"],
  [[71, 73, 75, 77], "Snow"],
  [[80, 81, 82], "Showers"],
  [[85, 86], "Snow showers", "Snow shwr"],
  [[95, 97], "Thunderstorm", "T-storm"],
  [[96, 99], "Storm with hail", "Hailstorm"],
];

const formatWeather = (current) => {
  if (!Number.isFinite(current?.temperature_2m)) return { text: "No weather" };
  const temperature = `${Math.round(current.temperature_2m)}°C`;
  const condition = conditions.find(([codes]) =>
    codes.includes(current.weather_code),
  );
  if (!condition) return { text: temperature };
  const [, label, shortLabel = label] = condition;
  return {
    text: `${temperature} · ${shortLabel}`,
    title: `${temperature} · ${label}`,
  };
};

const weatherInterval = 15 * 60000;
let cities = [];
let weather = [];
let nextWeatherCheck = 0;

export const refreshFrequency = 15000;
export const command = async () => {
  if (Date.now() >= nextWeatherCheck) {
    nextWeatherCheck = Date.now() + weatherInterval;
    cities = [];
    weather = [];
    try {
      cities = await readCities();
      if (!cities.length) return { weather, time: Date.now() };
      const forecast = JSON.parse(
        await run(
          `/usr/bin/curl --fail --silent --show-error --max-time 8 '${forecastUrl(cities)}'`,
        ),
      );
      weather = Array.isArray(forecast) ? forecast : [forecast];
    } catch {
      weather = [];
    }
  }
  return { weather, time: Date.now() };
};

export const render = ({ output }) => {
  if (!cities.length) return null;
  const date = new Date(output?.time ?? Date.now());
  return (
    <section>
      <h2>Weather</h2>
      <ul>
        {cities.map(({ name, clock }, index) => {
          const { text, title } = formatWeather(
            output?.weather?.[index]?.current,
          );
          return (
            <li key={name}>
              <span className="city">{name}</span>
              <span className="label conditions" title={title}>
                {text}
              </span>
              <time className="value">{clock.format(date)}</time>
            </li>
          );
        })}
      </ul>
    </section>
  );
};
